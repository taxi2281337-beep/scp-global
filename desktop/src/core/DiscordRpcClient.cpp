#include "DiscordRpcClient.hpp"
#include <sstream>
#include <iomanip>
#include <cstring>

DiscordRpcClient::DiscordRpcClient(std::string clientId)
    : m_clientId(std::move(clientId))
{
    m_desired.startTimestamp = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

DiscordRpcClient::~DiscordRpcClient() {
    stop();
}

void DiscordRpcClient::start() {
    if (m_running.exchange(true)) return;
    m_thread = std::thread(&DiscordRpcClient::workerLoop, this);
}

void DiscordRpcClient::stop() {
    if (!m_running.exchange(false)) return;
    if (m_thread.joinable()) m_thread.join();
}

void DiscordRpcClient::setEnabled(bool enabled) {
    bool prev = m_enabled.exchange(enabled);
    if (prev != enabled) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_dirty = true;
    }
}

void DiscordRpcClient::updatePresence(const DiscordPresenceState& state) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!samePresence(m_desired, state)) {
        m_desired = state;
        m_dirty = true;
    }
}

bool DiscordRpcClient::samePresence(const DiscordPresenceState& a, const DiscordPresenceState& b) {
    if (a.details != b.details || a.state != b.state ||
        a.largeImageKey != b.largeImageKey || a.largeImageText != b.largeImageText ||
        a.startTimestamp != b.startTimestamp || a.buttons.size() != b.buttons.size()) {
        return false;
    }
    for (size_t i = 0; i < a.buttons.size(); ++i) {
        if (a.buttons[i].label != b.buttons[i].label || a.buttons[i].url != b.buttons[i].url) {
            return false;
        }
    }
    return true;
}

std::string DiscordRpcClient::escapeJson(const std::string& s) {
    std::ostringstream o;
    for (unsigned char c : s) {
        switch (c) {
            case '"':  o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b";  break;
            case '\f': o << "\\f";  break;
            case '\n': o << "\\n";  break;
            case '\r': o << "\\r";  break;
            case '\t': o << "\\t";  break;
            default:
                if (c < 0x20) {
                    o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << (int)c;
                } else {
                    o << c;
                }
        }
    }
    return o.str();
}

bool DiscordRpcClient::writeFrame(uint32_t opcode, const std::string& jsonPayload) {
    if (m_pipe == INVALID_HANDLE_VALUE) return false;
    uint32_t header[2] = { opcode, (uint32_t)jsonPayload.size() };

    std::vector<char> packet(sizeof(header) + jsonPayload.size());
    std::memcpy(packet.data(), header, sizeof(header));
    if (!jsonPayload.empty()) {
        std::memcpy(packet.data() + sizeof(header), jsonPayload.data(), jsonPayload.size());
    }

    DWORD written = 0;
    BOOL ok = WriteFile(m_pipe, packet.data(), (DWORD)packet.size(), &written, nullptr);
    return ok && written == (DWORD)packet.size();
}

bool DiscordRpcClient::readFrameNonBlocking(uint32_t& outOpcode, std::string& outPayload, int timeoutMs) {
    if (m_pipe == INVALID_HANDLE_VALUE) return false;
    outOpcode = 0;
    outPayload.clear();

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    DWORD avail = 0;
    while (true) {
        if (!PeekNamedPipe(m_pipe, nullptr, 0, nullptr, &avail, nullptr)) {
            return false;
        }
        if (avail >= 8) break;
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    uint32_t header[2] = {0, 0};
    DWORD readBytes = 0;
    if (!ReadFile(m_pipe, header, 8, &readBytes, nullptr) || readBytes != 8) {
        return false;
    }

    outOpcode = header[0];
    uint32_t len = header[1];
    if (len > 65536) return false;
    if (len == 0) return true;

    outPayload.resize(len);
    size_t got = 0;
    while (got < len) {
        if (!PeekNamedPipe(m_pipe, nullptr, 0, nullptr, &avail, nullptr)) return false;
        if (avail == 0) {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        DWORD chunk = 0;
        if (!ReadFile(m_pipe, &outPayload[got], (DWORD)(len - got), &chunk, nullptr) || chunk == 0) {
            return false;
        }
        got += chunk;
    }
    return true;
}

void DiscordRpcClient::drainIncoming() {
    if (m_pipe == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < 4; ++i) {
        DWORD avail = 0;
        if (!PeekNamedPipe(m_pipe, nullptr, 0, nullptr, &avail, nullptr)) {
            disconnect(false);
            return;
        }
        if (avail < 8) break;
        uint32_t op = 0;
        std::string payload;
        if (!readFrameNonBlocking(op, payload, 50)) {
            disconnect(false);
            return;
        }
        if (op == 3) {
            // PING -> PONG
            writeFrame(4, payload);
        } else if (op == 2) {
            // CLOSE from Discord
            disconnect(false);
            return;
        }
    }
}

bool DiscordRpcClient::tryConnect() {
    if (m_clientId.empty()) return false;
    if (m_pipe != INVALID_HANDLE_VALUE) return true;

    for (int idx = 0; idx < 10; ++idx) {
        std::wstring pipeName = std::wstring(L"\\\\.\\pipe\\discord-ipc-") + std::to_wstring(idx);
        HANDLE h = CreateFileW(
            pipeName.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0, nullptr, OPEN_EXISTING, 0, nullptr
        );
        if (h == INVALID_HANDLE_VALUE) continue;

        m_pipe = h;
        std::string hs = "{\"v\":1,\"client_id\":\"" + escapeJson(m_clientId) + "\"}";
        if (!writeFrame(0, hs)) {
            CloseHandle(m_pipe);
            m_pipe = INVALID_HANDLE_VALUE;
            continue;
        }

        uint32_t op = 0;
        std::string resp;
        if (readFrameNonBlocking(op, resp, 1200) && op == 1) {
            m_connected.store(true);
            return true;
        }

        CloseHandle(m_pipe);
        m_pipe = INVALID_HANDLE_VALUE;
    }

    m_connected.store(false);
    return false;
}

void DiscordRpcClient::disconnect(bool sendClearFirst) {
    if (m_pipe != INVALID_HANDLE_VALUE) {
        if (sendClearFirst) {
            sendClearActivity();
            writeFrame(2, "{}");
        }
        CloseHandle(m_pipe);
        m_pipe = INVALID_HANDLE_VALUE;
    }
    m_connected.store(false);
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hasSentAny = false;
    m_dirty = true;
}

bool DiscordRpcClient::sendClearActivity() {
    if (m_pipe == INVALID_HANDLE_VALUE) return false;
    DWORD pid = GetCurrentProcessId();
    uint64_t nonce = m_nonce++;
    std::ostringstream oss;
    oss << "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" << pid
        << ",\"activity\":null},\"nonce\":\"scpg-clr-" << nonce << "\"}";
    return writeFrame(1, oss.str());
}

bool DiscordRpcClient::sendActivity(const DiscordPresenceState& st) {
    if (m_pipe == INVALID_HANDLE_VALUE) return false;
    DWORD pid = GetCurrentProcessId();
    uint64_t nonce = m_nonce++;

    std::ostringstream oss;
    oss << "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" << pid << ",\"activity\":{";

    bool first = true;
    auto addComma = [&]() {
        if (!first) oss << ",";
        first = false;
    };

    if (!st.details.empty()) {
        addComma();
        oss << "\"details\":\"" << escapeJson(st.details) << "\"";
    }
    if (!st.state.empty()) {
        addComma();
        oss << "\"state\":\"" << escapeJson(st.state) << "\"";
    }
    if (st.startTimestamp > 0) {
        addComma();
        oss << "\"timestamps\":{\"start\":" << st.startTimestamp << "}";
    }
    if (!st.largeImageKey.empty()) {
        addComma();
        oss << "\"assets\":{\"large_image\":\"" << escapeJson(st.largeImageKey) << "\"";
        if (!st.largeImageText.empty()) {
            oss << ",\"large_text\":\"" << escapeJson(st.largeImageText) << "\"";
        }
        oss << "}";
    }
    if (!st.buttons.empty()) {
        addComma();
        oss << "\"buttons\":[";
        size_t count = st.buttons.size() > 2 ? 2 : st.buttons.size();
        for (size_t i = 0; i < count; ++i) {
            if (i > 0) oss << ",";
            oss << "{\"label\":\"" << escapeJson(st.buttons[i].label)
                << "\",\"url\":\"" << escapeJson(st.buttons[i].url) << "\"}";
        }
        oss << "]";
    }

    oss << "}},\"nonce\":\"scpg-" << nonce << "\"}";

    if (!writeFrame(1, oss.str())) {
        return false;
    }

    // Считываем ответ (не критично если Discord ответит позже — drainIncoming заберёт его)
    uint32_t op = 0;
    std::string resp;
    readFrameNonBlocking(op, resp, 150);
    return true;
}

void DiscordRpcClient::workerLoop() {
    auto lastConnectTry = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    auto lastSendTime   = std::chrono::steady_clock::now() - std::chrono::seconds(20);

    while (m_running.load()) {
        if (!m_enabled.load()) {
            if (m_pipe != INVALID_HANDLE_VALUE) {
                disconnect(true);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        auto now = std::chrono::steady_clock::now();
        if (m_pipe == INVALID_HANDLE_VALUE) {
            if (std::chrono::duration_cast<std::chrono::seconds>(now - lastConnectTry).count() >= 5) {
                lastConnectTry = now;
                if (tryConnect()) {
                    lastSendTime = now - std::chrono::seconds(20);
                }
            }
        } else {
            drainIncoming();
            if (m_pipe != INVALID_HANDLE_VALUE) {
                DiscordPresenceState copy;
                bool shouldSend = false;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    auto sinceSendSec = std::chrono::duration_cast<std::chrono::seconds>(now - lastSendTime).count();
                    if (!m_hasSentAny || (m_dirty && sinceSendSec >= 5)) {
                        copy = m_desired;
                        shouldSend = true;
                    }
                }
                if (shouldSend) {
                    if (sendActivity(copy)) {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_lastSent = copy;
                        m_hasSentAny = true;
                        m_dirty = false;
                        lastSendTime = std::chrono::steady_clock::now();
                    } else {
                        disconnect(false);
                    }
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(400));
    }

    disconnect(true);
}

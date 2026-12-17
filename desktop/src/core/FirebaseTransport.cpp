#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "FirebaseTransport.hpp"
#include "ScopedHInternet.hpp"
#include <windows.h>
#include <winhttp.h>
#include <chrono>
#include <random>
#include <sstream>
#include <iomanip>
#include <algorithm>

#pragma comment(lib, "winhttp.lib")

static std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(len, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], len);
    return w;
}

FirebaseTransport::FirebaseTransport(std::wstring host, std::string rootPath, std::string authToken)
    : m_rootPath(std::move(rootPath)), m_authToken(std::move(authToken))
{
    std::wstring h = std::move(host);
    while (!h.empty() && (h.front() == L' ' || h.front() == L'\t')) h.erase(h.begin());
    while (!h.empty() && (h.back() == L' ' || h.back() == L'\t' || h.back() == L'/')) h.pop_back();

    m_useHttps = true;
    m_port = INTERNET_DEFAULT_HTTPS_PORT;
    if (h.rfind(L"http://", 0) == 0) {
        m_useHttps = false;
        m_port = INTERNET_DEFAULT_HTTP_PORT;
        h.erase(0, 7);
    } else if (h.rfind(L"https://", 0) == 0) {
        m_useHttps = true;
        m_port = INTERNET_DEFAULT_HTTPS_PORT;
        h.erase(0, 8);
    }
    size_t slashPos = h.find(L'/');
    if (slashPos != std::wstring::npos) {
        h.resize(slashPos);
    }
    size_t colonPos = h.rfind(L':');
    if (colonPos != std::wstring::npos) {
        try {
            int p = std::stoi(h.substr(colonPos + 1));
            if (p > 0 && p <= 65535) m_port = static_cast<unsigned short>(p);
        } catch (...) {}
        h.resize(colonPos);
    }
    m_host = std::move(h);
    m_isLegacyFirebase = (m_host.find(L"firebasedatabase.app") != std::wstring::npos) ||
                         (m_host.find(L"firebaseio.com") != std::wstring::npos);
}

std::wstring FirebaseTransport::buildPath(const std::string& subPath) const {
    std::string full = m_rootPath + subPath;
    std::string tok;
    {
        std::lock_guard<std::mutex> lock(m_authMutex);
        tok = m_authToken;
    }
    if (!tok.empty()) {
        full += (full.find('?') == std::string::npos ? "?auth=" : "&auth=") + tok;
    }
    return utf8ToWide(full);
}

static std::string extractJsonStringField(const std::string& json, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return "";
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return "";
    size_t end = json.find('"', pos + 1);
    if (end == std::string::npos) return "";
    return json.substr(pos + 1, end - pos - 1);
}

static long long nowUnixSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

bool FirebaseTransport::authenticateAnonymous(const std::string& webApiKey) {
    if (webApiKey.empty()) return false;
    {
        std::lock_guard<std::mutex> lock(m_authMutex);
        m_webApiKey = webApiKey;
        if (!m_refreshToken.empty() && refreshAuthTokenLocked(nowUnixSec())) {
            return true;
        }
    }
    std::string resp;
    unsigned long status = 0, winErr = 0;
    std::wstring path = utf8ToWide("/v1/accounts:signUp?key=" + webApiKey);
    std::wstring authHost = m_isLegacyFirebase ? std::wstring(L"identitytoolkit.googleapis.com") : m_host;
    unsigned short authPort = m_isLegacyFirebase ? INTERNET_DEFAULT_HTTPS_PORT : m_port;
    bool authHttps = m_isLegacyFirebase ? true : m_useHttps;
    bool ok = httpRequestHost(authHost, L"POST", path, "{\"returnSecureToken\":true}", resp, status, winErr, L"application/json", authPort, authHttps);
    if (!ok || status < 200 || status >= 300) return false;

    std::string idToken = extractJsonStringField(resp, "idToken");
    std::string refreshToken = extractJsonStringField(resp, "refreshToken");
    std::string localId = extractJsonStringField(resp, "localId");
    std::string expiresStr = extractJsonStringField(resp, "expiresIn");
    long long ttl = 3600;
    if (!expiresStr.empty()) {
        try { ttl = std::stoll(expiresStr); } catch (...) {}
    }
    if (idToken.empty() || localId.empty()) return false;

    std::lock_guard<std::mutex> lock(m_authMutex);
    m_authToken = std::move(idToken);
    if (!refreshToken.empty()) m_refreshToken = std::move(refreshToken);
    m_authUid = std::move(localId);
    m_tokenExpiresAt = nowUnixSec() + (ttl > 60 ? ttl : 3600);
    return true;
}

bool FirebaseTransport::refreshAuthTokenLocked(long long nowSec) {
    if (m_webApiKey.empty() || m_refreshToken.empty()) return false;
    std::string key = m_webApiKey;
    std::string refTok = m_refreshToken;

    std::string resp;
    unsigned long status = 0, winErr = 0;
    std::wstring path = utf8ToWide("/v1/token?key=" + key);
    std::string body = "grant_type=refresh_token&refresh_token=" + refTok;
    std::wstring tokHost = m_isLegacyFirebase ? std::wstring(L"securetoken.googleapis.com") : m_host;
    unsigned short tokPort = m_isLegacyFirebase ? INTERNET_DEFAULT_HTTPS_PORT : m_port;
    bool tokHttps = m_isLegacyFirebase ? true : m_useHttps;
    bool ok = httpRequestHost(
        tokHost,
        L"POST",
        path,
        body,
        resp,
        status,
        winErr,
        L"application/x-www-form-urlencoded",
        tokPort,
        tokHttps
    );
    if (!ok || status < 200 || status >= 300) return false;

    std::string nextId = extractJsonStringField(resp, "id_token");
    std::string nextRef = extractJsonStringField(resp, "refresh_token");
    std::string nextUid = extractJsonStringField(resp, "user_id");
    std::string expStr = extractJsonStringField(resp, "expires_in");
    long long ttl = 3600;
    if (!expStr.empty()) {
        try { ttl = std::stoll(expStr); } catch (...) {}
    }
    if (nextId.empty()) return false;

    m_authToken = std::move(nextId);
    if (!nextRef.empty()) m_refreshToken = std::move(nextRef);
    if (!nextUid.empty()) m_authUid = std::move(nextUid);
    m_tokenExpiresAt = nowSec + (ttl > 60 ? ttl : 3600);
    return true;
}

void FirebaseTransport::ensureValidToken(bool forceRefresh) {
    long long now = nowUnixSec();
    std::string apiKeyCopy;
    bool needRefresh = false;
    {
        std::lock_guard<std::mutex> lock(m_authMutex);
        if (m_webApiKey.empty()) return;
        if (!forceRefresh && !m_authToken.empty() && now < (m_tokenExpiresAt - 300)) {
            return;
        }
        if (refreshAuthTokenLocked(now)) {
            return;
        }
        apiKeyCopy = m_webApiKey;
        needRefresh = true;
    }
    if (needRefresh && !apiKeyCopy.empty()) {
        authenticateAnonymous(apiKeyCopy);
    }
}

bool FirebaseTransport::bindVerifiedAccount(const std::string& robloxUid, const std::string& username) {
    std::string uid = getAuthUid();
    if (uid.empty() || robloxUid.empty()) return false;
    auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::ostringstream oss;
    oss << "{\"robloxId\":\"" << escapeJson(robloxUid) << "\",\"username\":\"" << escapeJson(username) << "\",\"verifiedAt\":" << nowSec << "}";
    std::string resp;
    unsigned long status = 0;
    return httpRequest(L"PUT", buildPath(std::string("/users/") + uid + std::string(".json")), oss.str(), resp, status) && status >= 200 && status < 300;
}

std::string FirebaseTransport::getAuthUid() const {
    std::lock_guard<std::mutex> lock(m_authMutex);
    return m_authUid;
}

void FirebaseTransport::setRefreshToken(const std::string& token) {
    std::lock_guard<std::mutex> lock(m_authMutex);
    if (!token.empty()) m_refreshToken = token;
}

std::string FirebaseTransport::getRefreshToken() const {
    std::lock_guard<std::mutex> lock(m_authMutex);
    return m_refreshToken;
}

std::string FirebaseTransport::escapeJson(const std::string& s) {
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

std::string FirebaseTransport::generateMessageId(const std::string& senderId) {
    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    static std::mt19937 rng((unsigned int)now);
    std::uniform_int_distribution<int> dist(1000, 9999);
    return "m_" + std::to_string(now) + "_" + senderId + "_" + std::to_string(dist(rng));
}

bool FirebaseTransport::httpRequestHost(
    const std::wstring& host,
    const std::wstring& method,
    const std::wstring& path,
    const std::string& body,
    std::string& outResponse,
    unsigned long& outStatus,
    unsigned long& outWinErr,
    const wchar_t* contentType,
    unsigned short port,
    bool useHttps)
{
    outResponse.clear();
    outStatus = 0;
    outWinErr = 0;

    ScopedHInternet hSession(WinHttpOpen(L"SCPGlobal/5.5", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!hSession) { outWinErr = GetLastError(); return false; }

    ScopedHInternet hConnect(WinHttpConnect(hSession.get(), host.c_str(), port, 0));
    if (!hConnect) { outWinErr = GetLastError(); return false; }

    DWORD reqFlags = useHttps ? WINHTTP_FLAG_SECURE : 0;
    ScopedHInternet hRequest(WinHttpOpenRequest(hConnect.get(), method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, reqFlags));
    if (!hRequest) { outWinErr = GetLastError(); return false; }

    WinHttpSetTimeouts(hRequest.get(), 6000, 6000, 6000, 6000);
    std::wstring headerStr;
    const wchar_t* headers = WINHTTP_NO_ADDITIONAL_HEADERS;
    DWORD headersLen = 0;
    if (!body.empty()) {
        headerStr = std::wstring(L"Content-Type: ") + (contentType ? contentType : L"application/json") + L"\r\nAccept: application/json\r\n";
        headers = headerStr.c_str();
        headersLen = (DWORD)-1L;
    }

    BOOL sent = WinHttpSendRequest(
        hRequest.get(),
        headers,
        headersLen,
        body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(),
        (DWORD)body.size(),
        (DWORD)body.size(),
        0
    );

    bool ok = false;
    if (sent && WinHttpReceiveResponse(hRequest.get(), nullptr)) {
        DWORD statusSize = sizeof(outStatus);
        WinHttpQueryHeaders(hRequest.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &outStatus, &statusSize, WINHTTP_NO_HEADER_INDEX);

        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest.get(), &avail) && avail > 0) {
            std::string chunk(avail, '\0');
            DWORD read = 0;
            if (WinHttpReadData(hRequest.get(), &chunk[0], avail, &read) && read > 0) {
                outResponse.append(chunk.data(), read);
            }
        }
        ok = (outStatus >= 200 && outStatus < 300);
    }

    if (!ok) outWinErr = GetLastError();
    return ok;
}

bool FirebaseTransport::httpRequest(const std::wstring& method, const std::wstring& path, const std::string& body, std::string& outResponse, unsigned long& outStatus) {
    ensureValidToken(false);
    unsigned long winErr = 0;
    bool ok = httpRequestHost(m_host, method, path, body, outResponse, outStatus, winErr, L"application/json", m_port, m_useHttps);
    if (!ok && outStatus == 401) {
        ensureValidToken(true);
        // Strip old auth query param and re-append fresh token
        std::wstring cleanPath = path;
        size_t pos = cleanPath.find(L"auth=");
        if (pos != std::wstring::npos && pos > 0) {
            cleanPath.resize(pos - 1);
            std::string tok;
            {
                std::lock_guard<std::mutex> lock(m_authMutex);
                tok = m_authToken;
            }
            if (!tok.empty()) {
                cleanPath += (cleanPath.find(L'?') == std::wstring::npos ? L"?auth=" : L"&auth=") + utf8ToWide(tok);
            }
        }
        ok = httpRequestHost(m_host, method, cleanPath, body, outResponse, outStatus, winErr, L"application/json", m_port, m_useHttps);
    }
    m_lastHttpStatus.store(outStatus);
    m_lastWinError.store(ok ? 0 : winErr);
    return ok;
}

static std::vector<std::string> extractTopLevelObjects(const std::string& json) {
    std::vector<std::string> objects;
    size_t rootStart = json.find('{');
    if (rootStart == std::string::npos) return objects;

    int depth = 0;
    bool inString = false;
    size_t childStart = std::string::npos;

    for (size_t i = rootStart; i < json.size(); ++i) {
        char c = json[i];
        if (inString) {
            if (c == '\\' && i + 1 < json.size()) {
                ++i;
            } else if (c == '"') {
                inString = false;
            }
        } else {
            if (c == '"') {
                inString = true;
            } else if (c == '{') {
                ++depth;
                if (depth == 2) childStart = i;
            } else if (c == '}') {
                if (depth == 2 && childStart != std::string::npos) {
                    objects.push_back(json.substr(childStart, i - childStart + 1));
                    childStart = std::string::npos;
                }
                --depth;
                if (depth == 0) break;
            }
        }
    }
    return objects;
}

static std::string extractJsonString(const std::string& obj, const std::string& key) {
    std::string pattern = "\"" + key + "\":\"";
    size_t pos = obj.find(pattern);
    if (pos == std::string::npos) return "";
    pos += pattern.size();
    std::string out;
    for (size_t i = pos; i < obj.size(); ++i) {
        if (obj[i] == '\\' && i + 1 < obj.size()) {
            char next = obj[++i];
            if (next == 'n') out.push_back('\n');
            else if (next == 't') out.push_back('\t');
            else out.push_back(next);
        } else if (obj[i] == '"') {
            break;
        } else {
            out.push_back(obj[i]);
        }
    }
    return out;
}

static double extractJsonNumber(const std::string& obj, const std::string& key, bool* found = nullptr) {
    std::string pattern = "\"" + key + "\":";
    size_t pos = obj.find(pattern);
    if (pos == std::string::npos) {
        if (found) *found = false;
        return 0.0;
    }
    pos += pattern.size();
    try {
        double v = std::stod(obj.substr(pos));
        if (found) *found = true;
        return v;
    } catch (...) {
        if (found) *found = false;
        return 0.0;
    }
}

static bool extractJsonBool(const std::string& obj, const std::string& key) {
    std::string pattern = "\"" + key + "\":true";
    return obj.find(pattern) != std::string::npos;
}

bool FirebaseTransport::sendDirectMessage(
    const std::string& senderId,
    const std::string& senderName,
    const std::string& senderTeam,
    const std::string& text,
    const std::string& mode,
    const std::string& channel,
    std::string& outError,
    std::string* outMsgId)
{
    if (text.empty() || text.size() > 600) {
        outError = "Message length must be 1..600 bytes";
        return false;
    }

    std::string msgId = generateMessageId(senderId);
    if (outMsgId) *outMsgId = msgId;

    auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    std::ostringstream json;
    json << "{"
         << "\"id\":\"" << escapeJson(msgId) << "\","
         << "\"senderId\":\"" << escapeJson(senderId) << "\","
         << "\"senderName\":\"" << escapeJson(senderName.empty() ? senderId : senderName) << "\","
         << "\"senderTeam\":\"" << escapeJson(senderTeam) << "\","
         << "\"text\":\"" << escapeJson(text) << "\","
         << "\"mode\":\"" << escapeJson(mode) << "\","
         << "\"channel\":\"" << escapeJson(channel) << "\","
         << "\"serverTime\":" << nowSec
         << "}";

    std::string payload = json.str();
    std::string resp;
    unsigned long status = 0;
    bool ok = httpRequest(L"PUT", buildPath(std::string("/messages/") + msgId + std::string(".json")), payload, resp, status);
    if (!ok) {
        outError = "HTTP " + std::to_string(status) + ": " + resp;
    } else {
        // Дублируем запись в /chat_logs для модераторов (хранится 30 мин, не замедляя опрос /messages)
        std::string logResp;
        unsigned long logSt = 0;
        httpRequest(L"PUT", buildPath(std::string("/chat_logs/") + msgId + std::string(".json")), payload, logResp, logSt);
    }
    return ok;
}

std::vector<InboxMessage> FirebaseTransport::pollDirectMessages(bool& outSuccess) {
    std::vector<InboxMessage> result;
    std::string resp;
    unsigned long status = 0;
    outSuccess = httpRequest(L"GET", buildPath("/messages.json?orderBy=%22serverTime%22&limitToLast=25"), "", resp, status);
    if (!outSuccess) {
        outSuccess = httpRequest(L"GET", buildPath("/messages.json"), "", resp, status);
    }
    if (!outSuccess || resp.empty() || resp == "null") {
        return result;
    }

    auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    {
        std::lock_guard<std::mutex> lock(m_seenMutex);
        m_expiredIds.clear();
        for (const auto& block : extractTopLevelObjects(resp)) {
            std::string id = extractJsonString(block, "id");
            if (id.empty()) continue;

            long long st = (long long)extractJsonNumber(block, "serverTime");
            if (st > 1700000000LL && (nowSec - st) > 180LL) {
                m_expiredIds.push_back(id);
                m_seenIds.insert(id);
                continue;
            }

            if (m_seenIds.count(id)) continue;

            InboxMessage m;
            m.id = id;
            m.senderId = extractJsonString(block, "senderId");
            m.senderName = extractJsonString(block, "senderName");
            m.senderTeam = extractJsonString(block, "senderTeam");
            m.text = extractJsonString(block, "text");
            m.mode = extractJsonString(block, "mode");
            m.channel = extractJsonString(block, "channel");
            m.serverTime = st;

            m_seenIds.insert(m.id);
            result.push_back(std::move(m));
        }
    }

    std::sort(result.begin(), result.end(), [](const InboxMessage& a, const InboxMessage& b) {
        if (a.serverTime != b.serverTime) return a.serverTime < b.serverTime;
        return a.id < b.id;
    });

    return result;
}

std::unordered_map<std::string, PlayerRecord> FirebaseTransport::fetchPlayers(bool& outSuccess) {
    std::unordered_map<std::string, PlayerRecord> players;
    std::string resp;
    unsigned long status = 0;
    outSuccess = httpRequest(L"GET", buildPath(std::string("/players.json")), "", resp, status);
    if (!outSuccess || resp.empty() || resp == "null") {
        return players;
    }

    for (const auto& block : extractTopLevelObjects(resp)) {
        PlayerRecord p;
        p.userId = extractJsonString(block, "userId");
        if (p.userId.empty()) continue;

        p.username = extractJsonString(block, "username");
        p.team = extractJsonString(block, "team");
        p.tool = extractJsonString(block, "tool");
        p.hasRadio = extractJsonBool(block, "hasRadio");
        p.holdingRadio = extractJsonBool(block, "holdingRadio");
        p.online = extractJsonBool(block, "online");

        bool fx = false, fy = false, fz = false;
        p.x = extractJsonNumber(block, "x", &fx);
        p.y = extractJsonNumber(block, "y", &fy);
        p.z = extractJsonNumber(block, "z", &fz);
        p.hasPosition = (fx && fy && fz);

        players[p.userId] = std::move(p);
    }

    return players;
}

bool FirebaseTransport::checkServerOnline(std::string& outRawJson) {
    unsigned long status = 0;
    return httpRequest(L"GET", buildPath(std::string("/server.json")), "", outRawJson, status);
}

int FirebaseTransport::cleanupExpiredMessages(int maxDeletes) {
    std::vector<std::string> batch;
    {
        std::lock_guard<std::mutex> lock(m_seenMutex);
        while (!m_expiredIds.empty() && (int)batch.size() < maxDeletes) {
            batch.push_back(m_expiredIds.back());
            m_expiredIds.pop_back();
        }
    }

    int deleted = 0;
    for (const auto& id : batch) {
        std::string resp;
        unsigned long status = 0;
        if (httpRequest(L"DELETE", buildPath(std::string("/messages/") + id + std::string(".json")), "", resp, status)) {
            ++deleted;
        }
    }
    return deleted;
}

std::unordered_map<std::string, ModeratorRecord> FirebaseTransport::fetchModerators(bool& outSuccess) {
    std::unordered_map<std::string, ModeratorRecord> mods;
    std::string resp;
    unsigned long status = 0;
    outSuccess = httpRequest(L"GET", buildPath(std::string("/moderators.json")), "", resp, status);
    if (!outSuccess || resp.empty() || resp == "null") {
        return mods;
    }

    for (const auto& block : extractTopLevelObjects(resp)) {
        ModeratorRecord r;
        r.userId = extractJsonString(block, "userId");
        if (r.userId.empty()) continue;
        r.username = extractJsonString(block, "username");
        r.role = extractJsonString(block, "role");
        if (r.role.empty()) r.role = "mod";
        mods[r.userId] = std::move(r);
    }
    return mods;
}

bool FirebaseTransport::setModerator(const std::string& userId, const std::string& username, bool grant, std::string& outError) {
    if (userId.empty()) {
        outError = "Empty UserId";
        return false;
    }
    std::string resp;
    unsigned long status = 0;
    if (grant) {
        auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        std::ostringstream json;
        json << "{"
             << "\"userId\":\"" << escapeJson(userId) << "\","
             << "\"username\":\"" << escapeJson(username.empty() ? userId : username) << "\","
             << "\"role\":\"mod\","
             << "\"updatedAt\":" << nowSec
             << "}";
        bool ok = httpRequest(L"PUT", buildPath(std::string("/moderators/") + userId + std::string(".json")), json.str(), resp, status);
        if (!ok) outError = "HTTP " + std::to_string(status);
        return ok;
    } else {
        bool ok = httpRequest(L"DELETE", buildPath(std::string("/moderators/") + userId + std::string(".json")), "", resp, status);
        if (!ok) outError = "HTTP " + std::to_string(status);
        return ok;
    }
}

std::vector<InboxMessage> FirebaseTransport::fetchChatLogs(bool& outSuccess) {
    std::vector<InboxMessage> logs;
    std::string resp;
    unsigned long status = 0;
    outSuccess = httpRequest(L"GET", buildPath(std::string("/chat_logs.json")), "", resp, status);
    if (!outSuccess || resp.empty() || resp == "null") {
        return logs;
    }

    auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    std::vector<std::string> expired;
    for (const auto& block : extractTopLevelObjects(resp)) {
        std::string id = extractJsonString(block, "id");
        if (id.empty()) continue;
        long long st = (long long)extractJsonNumber(block, "serverTime");
        // Логи хранятся 30 минут (1800 сек)
        if (st > 1700000000LL && (nowSec - st) > 1800LL) {
            expired.push_back(id);
            continue;
        }
        InboxMessage m;
        m.id = id;
        m.senderId = extractJsonString(block, "senderId");
        m.senderName = extractJsonString(block, "senderName");
        m.senderTeam = extractJsonString(block, "senderTeam");
        m.text = extractJsonString(block, "text");
        m.mode = extractJsonString(block, "mode");
        m.channel = extractJsonString(block, "channel");
        m.serverTime = st;
        logs.push_back(std::move(m));
    }

    {
        std::lock_guard<std::mutex> lock(m_seenMutex);
        m_expiredLogIds = std::move(expired);
    }

    std::sort(logs.begin(), logs.end(), [](const InboxMessage& a, const InboxMessage& b) {
        if (a.serverTime != b.serverTime) return a.serverTime < b.serverTime;
        return a.id < b.id;
    });
    return logs;
}

int FirebaseTransport::cleanupExpiredChatLogs(int maxDeletes) {
    std::vector<std::string> batch;
    {
        std::lock_guard<std::mutex> lock(m_seenMutex);
        while (!m_expiredLogIds.empty() && (int)batch.size() < maxDeletes) {
            batch.push_back(m_expiredLogIds.back());
            m_expiredLogIds.pop_back();
        }
    }
    int deleted = 0;
    for (const auto& id : batch) {
        std::string resp;
        unsigned long status = 0;
        if (httpRequest(L"DELETE", buildPath(std::string("/chat_logs/") + id + std::string(".json")), "", resp, status)) {
            ++deleted;
        }
    }
    return deleted;
}

static std::string extractJsonIntString(const std::string& obj, const std::string& key) {
    std::string pattern = "\"" + key + "\":";
    size_t pos = obj.find(pattern);
    if (pos == std::string::npos) return "";
    pos += pattern.size();
    while (pos < obj.size() && (obj[pos] == ' ' || obj[pos] == '\t')) ++pos;
    std::string digits;
    while (pos < obj.size() && obj[pos] >= '0' && obj[pos] <= '9') {
        digits.push_back(obj[pos++]);
    }
    return digits;
}

static bool isAllDigits(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

bool FirebaseTransport::resolveRobloxUserId(
    const std::string& usernameOrId,
    std::string& outUserId,
    std::string& outCanonicalName,
    std::string& outError)
{
    outUserId.clear();
    outCanonicalName.clear();

    // Убираем пробелы и ведущую @
    size_t a = usernameOrId.find_first_not_of(" \t\r\n@");
    if (a == std::string::npos) {
        outError = "Введи ник в Roblox";
        return false;
    }
    size_t b = usernameOrId.find_last_not_of(" \t\r\n");
    std::string clean = usernameOrId.substr(a, b - a + 1);

    // Если ввели сразу числовой UserId — поддерживаем и это
    if (isAllDigits(clean)) {
        outUserId = clean;
        return true;
    }

    // Резолвим ник -> UserId через официальный Roblox Users API
    std::string body = "{\"usernames\":[\"" + escapeJson(clean) + "\"],\"excludeBannedUsers\":false}";
    std::string resp;
    unsigned long status = 0;
    unsigned long winErr = 0;
    bool ok = httpRequestHost(std::wstring(L"users.roblox.com"), L"POST", std::wstring(L"/v1/usernames/users"), body, resp, status, winErr);
    if (!ok) {
        outError = "Roblox API HTTP " + std::to_string(status) + " (ERR " + std::to_string(winErr) + ")";
        return false;
    }

    std::string idStr = extractJsonIntString(resp, "id");
    if (idStr.empty()) {
        outError = "Игрока «" + clean + "» в Roblox не нашлось";
        return false;
    }

    outUserId = idStr;
    outCanonicalName = extractJsonString(resp, "name");
    return true;
}

bool FirebaseTransport::requestInGameVerifyCode(
    const std::string& usernameOrId,
    std::string& outUserId,
    std::string& outUsername,
    std::string& outError)
{
    if (!resolveRobloxUserId(usernameOrId, outUserId, outUsername, outError)) {
        return false;
    }
    if (outUsername.empty()) outUsername = usernameOrId;

    auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::ostringstream oss;
    oss << "{\"requestedAt\":" << nowSec << ",\"username\":\"" << escapeJson(outUsername) << "\"}";

    std::string resp;
    unsigned long status = 0;
    bool ok = httpRequest(L"PUT", buildPath(std::string("/verify_req/") + outUserId + std::string(".json")), oss.str(), resp, status);
    if (!ok) {
        outError = "Не удалось отправить запрос на сервер (HTTP " + std::to_string(status) + ")";
        return false;
    }
    return true;
}

BioVerifyResult FirebaseTransport::verifyInGameCode(const std::string& usernameOrId, const std::string& enteredCode) {
    BioVerifyResult res;
    std::string resolvedId, canonicalName, resolveErr;
    if (!resolveRobloxUserId(usernameOrId, resolvedId, canonicalName, resolveErr)) {
        res.error = resolveErr;
        return res;
    }
    res.userId = resolvedId;
    res.username = canonicalName.empty() ? usernameOrId : canonicalName;

    std::string cleanCode;
    for (char c : enteredCode) {
        if (c >= '0' && c <= '9') cleanCode.push_back(c);
    }
    if (cleanCode.size() != 4) {
        res.error = "Введи 4 цифры кода с экрана игры";
        return res;
    }

    if (!m_isLegacyFirebase) {
        ensureValidToken(false);
        std::string uid = getAuthUid();
        std::ostringstream payload;
        payload << "{\"robloxId\":\"" << escapeJson(resolvedId)
                << "\",\"code\":\"" << escapeJson(cleanCode)
                << "\",\"uid\":\"" << escapeJson(uid)
                << "\",\"username\":\"" << escapeJson(res.username) << "\"}";
        std::string vResp;
        unsigned long vSt = 0;
        if (httpRequest(L"POST", buildPath("/verify/complete"), payload.str(), vResp, vSt) && vSt >= 200 && vSt < 300) {
            std::string serverUser = extractJsonString(vResp, "username");
            if (!serverUser.empty()) res.username = serverUser;
            res.verified = true;
            return res;
        }
        if (vSt == 404) res.error = "Код ещё не готов. Нажми «Получить код», находясь на сервере.";
        else if (vSt == 409) res.error = "Этот код уже был использован. Запроси новый.";
        else if (vSt == 410) res.error = "Срок действия кода истёк. Запроси новый.";
        else if (vSt == 400) res.error = "Код не совпал. Проверь 4 цифры на экране игры.";
        else res.error = "Ошибка проверки кода (HTTP " + std::to_string(vSt) + ")";
        return res;
    }

    std::string resp;
    unsigned long status = 0;
    bool ok = httpRequest(L"GET", buildPath(std::string("/verify_codes/") + resolvedId + std::string(".json")), "", resp, status);
    if (!ok || resp.empty() || resp == "null") {
        res.error = "Код ещё не готов. Нажми «Получить код», находясь на сервере.";
        return res;
    }

    std::string serverCode = extractJsonString(resp, "code");
    std::string serverUser = extractJsonString(resp, "username");
    if (!serverUser.empty()) res.username = serverUser;

    if (serverCode.empty()) {
        res.error = "Код не найден. Запроси его заново.";
        return res;
    }

    if (serverCode == cleanCode) {
        res.verified = true;
        std::string delResp;
        unsigned long delSt = 0;
        httpRequest(L"DELETE", buildPath(std::string("/verify_codes/") + resolvedId + std::string(".json")), "", delResp, delSt);
    } else {
        res.error = "Код не совпал. Проверь цифры на экране игры.";
    }
    return res;
}

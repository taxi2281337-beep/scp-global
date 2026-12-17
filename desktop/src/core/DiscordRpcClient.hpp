#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <chrono>
#include <cstdint>

struct DiscordRpcButton {
    std::string label;
    std::string url;
};

struct DiscordPresenceState {
    std::string details;
    std::string state;
    std::string largeImageKey = "logo";
    std::string largeImageText = "Area 124";
    std::vector<DiscordRpcButton> buttons;
    int64_t startTimestamp = 0;
};

// Лёгкий нативный клиент Discord Rich Presence через Windows Named Pipes (без сторонних DLL)
class DiscordRpcClient {
public:
    explicit DiscordRpcClient(std::string clientId);
    ~DiscordRpcClient();

    void start();
    void stop();

    void setEnabled(bool enabled);
    bool isEnabled() const { return m_enabled.load(); }
    bool isConnected() const { return m_connected.load(); }

    void updatePresence(const DiscordPresenceState& state);

private:
    std::string m_clientId;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_enabled{true};
    std::atomic<bool> m_connected{false};
    std::thread m_thread;

    mutable std::mutex m_mutex;
    DiscordPresenceState m_desired;
    DiscordPresenceState m_lastSent;
    bool m_dirty = true;
    bool m_hasSentAny = false;
    uint64_t m_nonce = 1;

    HANDLE m_pipe = INVALID_HANDLE_VALUE;

    void workerLoop();
    bool tryConnect();
    void disconnect(bool sendClearFirst);
    bool writeFrame(uint32_t opcode, const std::string& jsonPayload);
    bool readFrameNonBlocking(uint32_t& outOpcode, std::string& outPayload, int timeoutMs);
    void drainIncoming();
    bool sendActivity(const DiscordPresenceState& st);
    bool sendClearActivity();

    static std::string escapeJson(const std::string& s);
    static bool samePresence(const DiscordPresenceState& a, const DiscordPresenceState& b);
};

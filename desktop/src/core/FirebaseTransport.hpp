#pragma once
#include <string>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <mutex>
#include <atomic>

struct PlayerRecord {
    std::string userId;
    std::string username;
    std::string team;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    bool hasPosition = false;
    std::string tool;
    bool hasRadio = false;
    bool holdingRadio = false;
    bool online = false;
};

struct InboxMessage {
    std::string id;
    std::string senderId;
    std::string senderName;
    std::string senderTeam;
    std::string text;
    std::string mode;     // "whisper", "normal", "shout", "radio"
    std::string channel;  // For radio mode: "SITE", "MTF", "SEC", "SCI", "MED", "O5"
    double distance = 0.0;
    bool distanceKnown = false;
    long long serverTime = 0;
};

struct ModeratorRecord {
    std::string userId;
    std::string username;
    std::string role; // "mod" | "owner"
};

struct BioVerifyResult {
    bool verified = false;
    std::string userId;
    std::string username;
    std::string displayName;
    std::string error;
};

class FirebaseTransport {
public:
    FirebaseTransport(std::wstring host, std::string rootPath, std::string authToken = "");

    bool authenticateAnonymous(const std::string& webApiKey);
    bool bindVerifiedAccount(const std::string& robloxUid, const std::string& username);
    std::string getAuthUid() const;
    void setRefreshToken(const std::string& token);
    std::string getRefreshToken() const;

    bool sendDirectMessage(
        const std::string& senderId,
        const std::string& senderName,
        const std::string& senderTeam,
        const std::string& text,
        const std::string& mode,
        const std::string& channel,
        std::string& outError,
        std::string* outMsgId = nullptr
    );

    std::vector<InboxMessage> pollDirectMessages(bool& outSuccess);
    std::unordered_map<std::string, PlayerRecord> fetchPlayers(bool& outSuccess);
    bool checkServerOnline(std::string& outRawJson);
    // Автоочистка устаревших сообщений в Firebase (удаляет пачками до maxDeletes штук)
    int cleanupExpiredMessages(int maxDeletes = 3);
    // Модераторы и облачные логи чата (хранятся 30 минут)
    std::unordered_map<std::string, ModeratorRecord> fetchModerators(bool& outSuccess);
    bool setModerator(const std::string& userId, const std::string& username, bool grant, std::string& outError);
    std::vector<InboxMessage> fetchChatLogs(bool& outSuccess);
    int cleanupExpiredChatLogs(int maxDeletes = 5);

    // Поиск UserId по нику через users.roblox.com/v1/usernames/users (или прямое использование числового ID)
    static bool resolveRobloxUserId(const std::string& usernameOrId, std::string& outUserId, std::string& outCanonicalName, std::string& outError);
    // Верификация аккаунта через 4-значный код в PlayerGui на сервере
    bool requestInGameVerifyCode(const std::string& usernameOrId, std::string& outUserId, std::string& outUsername, std::string& outError);
    BioVerifyResult verifyInGameCode(const std::string& usernameOrId, const std::string& enteredCode);

    unsigned long getLastHttpStatus() const { return m_lastHttpStatus.load(); }
    unsigned long getLastWinError() const { return m_lastWinError.load(); }
    void markSeen(const std::string& msgId) {
        std::lock_guard<std::mutex> lock(m_seenMutex);
        m_seenIds.insert(msgId);
    }

private:
    std::wstring m_host;
    unsigned short m_port = 443;
    bool m_useHttps = true;
    bool m_isLegacyFirebase = false;
    std::string m_rootPath;
    mutable std::mutex m_authMutex;
    std::string m_webApiKey;
    std::string m_authToken;
    std::string m_refreshToken;
    std::string m_authUid;
    long long m_tokenExpiresAt = 0;
    mutable std::mutex m_seenMutex;
    std::unordered_set<std::string> m_seenIds;
    std::vector<std::string> m_expiredIds;
    std::vector<std::string> m_expiredLogIds;
    std::atomic<unsigned long> m_lastHttpStatus{0};
    std::atomic<unsigned long> m_lastWinError{0};

    static bool httpRequestHost(
        const std::wstring& host,
        const std::wstring& method,
        const std::wstring& path,
        const std::string& body,
        std::string& outResponse,
        unsigned long& outStatus,
        unsigned long& outWinErr,
        const wchar_t* contentType = L"application/json",
        unsigned short port = 443,
        bool useHttps = true
    );
    bool refreshAuthTokenLocked(long long nowSec);
    void ensureValidToken(bool forceRefresh = false);

    bool httpRequest(const std::wstring& method, const std::wstring& path, const std::string& body, std::string& outResponse, unsigned long& outStatus);
    std::wstring buildPath(const std::string& subPath) const;
    static std::string escapeJson(const std::string& s);
    static std::string generateMessageId(const std::string& senderId);
};

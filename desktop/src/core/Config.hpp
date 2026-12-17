#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <vector>
#include <cstring>
#include <cstdint>
#include <algorithm>
#include <sstream>
#include <fstream>
#ifndef SCP_FIREBASE_HOST
#define SCP_FIREBASE_HOST ""
#endif
#ifndef SCP_FIREBASE_ROOT
#define SCP_FIREBASE_ROOT "/scp_global"
#endif
#ifndef SCP_FIREBASE_API_KEY
#define SCP_FIREBASE_API_KEY ""
#endif
#ifndef SCP_DISCORD_APP_ID
#define SCP_DISCORD_APP_ID ""
#endif
#ifndef SCP_OWNER_USER_ID
#define SCP_OWNER_USER_ID ""
#endif

struct SavedAccount {
    std::string userId;
    std::string username;
};

struct AppConfig {
    std::string host = SCP_FIREBASE_HOST;
    std::string rootPath = SCP_FIREBASE_ROOT;
    std::string webApiKey = SCP_FIREBASE_API_KEY;
    std::string discordAppId = SCP_DISCORD_APP_ID;
    std::string ownerUserId = SCP_OWNER_USER_ID;
    std::string authToken = "";
    std::string refreshToken = "";

    // Текущий активный аккаунт + список всех подтверждённых через Bio аккаунтов
    std::string userId = "";
    std::string verifiedUsername = "";
    bool bioVerified = false;
    std::string savedBioCode = "";
    std::vector<SavedAccount> savedAccounts;

    float uiScale = 1.0f;
    float opacity = 0.96f;
    int ocrIntervalMs = 260;
    bool showChatBox = true;
    bool enforceProximity = false;
    bool discordRpcEnabled = true;

    float chatOffsetX = 0.0f;
    float chatOffsetY = 0.0f;
    float pillOffsetX = 0.0f;
    float pillOffsetY = 0.0f;
    float bioOffsetX = 0.0f;
    float bioOffsetY = 0.0f;
    float modLogOffsetX = 0.0f;
    float modLogOffsetY = 0.0f;
    float radioOffsetX = 0.0f;
    float radioOffsetY = 0.0f;
    bool radioCollapsed = false;

    static std::wstring regPath() { return std::wstring(L"Software\\SCPGlobalChat"); }

    const SavedAccount* findSavedAccount(const std::string& uid) const {
        for (const auto& acc : savedAccounts) {
            if (acc.userId == uid) return &acc;
        }
        return nullptr;
    }

    void upsertSavedAccount(const std::string& uid, const std::string& username) {
        if (uid.empty()) return;
        for (auto& acc : savedAccounts) {
            if (acc.userId == uid) {
                if (!username.empty()) acc.username = username;
                return;
            }
        }
        savedAccounts.push_back({uid, username.empty() ? uid : username});
    }

    void removeSavedAccount(const std::string& uid) {
        savedAccounts.erase(
            std::remove_if(savedAccounts.begin(), savedAccounts.end(),
                [&](const SavedAccount& a) { return a.userId == uid; }),
            savedAccounts.end()
        );
        if (userId == uid) {
            userId.clear();
            verifiedUsername.clear();
            bioVerified = false;
        }
    }

    static std::string serializeAccounts(const std::vector<SavedAccount>& list) {
        std::ostringstream oss;
        for (size_t i = 0; i < list.size(); ++i) {
            if (i > 0) oss << ';';
            oss << list[i].userId << ':' << list[i].username;
        }
        return oss.str();
    }

    static std::vector<SavedAccount> deserializeAccounts(const std::string& raw) {
        std::vector<SavedAccount> list;
        if (raw.empty()) return list;
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t sep = raw.find(';', pos);
            std::string token = (sep == std::string::npos) ? raw.substr(pos) : raw.substr(pos, sep - pos);
            size_t col = token.find(':');
            if (col != std::string::npos) {
                std::string id = token.substr(0, col);
                std::string name = token.substr(col + 1);
                if (!id.empty()) {
                    list.push_back({id, name.empty() ? id : name});
                }
            }
            if (sep == std::string::npos) break;
            pos = sep + 1;
        }
        return list;
    }

    static std::wstring utf8ToWide(const std::string& s) {
        if (s.empty()) return L"";
        int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
        if (len <= 0) return L"";
        std::wstring w(len, 0);
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], len);
        return w;
    }

    static std::string wideToUtf8(const std::wstring& w) {
        if (w.empty()) return "";
        int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        if (len <= 0) return "";
        std::string s(len, 0);
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], len, nullptr, nullptr);
        return s;
    }

    static bool readRegString(HKEY hKey, const wchar_t* name, std::string& out) {
        DWORD type = 0;
        DWORD sizeBytes = 0;
        if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &sizeBytes) != ERROR_SUCCESS) return false;
        if (type != REG_SZ || sizeBytes < sizeof(wchar_t)) return false;
        std::wstring buf(sizeBytes / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<LPBYTE>(&buf[0]), &sizeBytes) != ERROR_SUCCESS) return false;
        while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
        out = wideToUtf8(buf);
        return true;
    }

    static bool readRegDword(HKEY hKey, const wchar_t* name, DWORD& out) {
        DWORD type = 0;
        DWORD sizeBytes = sizeof(DWORD);
        DWORD val = 0;
        if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &sizeBytes) != ERROR_SUCCESS) return false;
        if (type != REG_DWORD) return false;
        out = val;
        return true;
    }

    static bool readRegFloat(HKEY hKey, const wchar_t* name, float& out) {
        DWORD bits = 0;
        if (!readRegDword(hKey, name, bits)) return false;
        float v = 0.0f;
        static_assert(sizeof(float) == sizeof(DWORD), "float must be 32-bit");
        std::memcpy(&v, &bits, sizeof(float));
        if (v == v && v > -10000.0f && v < 10000.0f) {
            out = v;
            return true;
        }
        return false;
    }

    static void writeRegString(HKEY hKey, const wchar_t* name, const std::string& val) {
        std::wstring w = utf8ToWide(val);
        DWORD bytes = (DWORD)((w.size() + 1) * sizeof(wchar_t));
        RegSetValueExW(hKey, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(w.c_str()), bytes);
    }

    static void writeRegDword(HKEY hKey, const wchar_t* name, DWORD val) {
        RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(DWORD));
    }

    static void writeRegFloat(HKEY hKey, const wchar_t* name, float val) {
        DWORD bits = 0;
        std::memcpy(&bits, &val, sizeof(float));
        writeRegDword(hKey, name, bits);
    }

    static std::string readSimpleJsonValue(const std::string& raw, const std::string& key) {
        std::string pat = "\"" + key + "\"";
        size_t pos = raw.find(pat);
        if (pos == std::string::npos) return "";
        pos = raw.find(':', pos + pat.size());
        if (pos == std::string::npos) return "";
        pos = raw.find('"', pos + 1);
        if (pos == std::string::npos) return "";
        size_t end = raw.find('"', pos + 1);
        if (end == std::string::npos) return "";
        return raw.substr(pos + 1, end - pos - 1);
    }

    static void applyLocalJsonConfig(AppConfig& cfg) {
        wchar_t exePath[MAX_PATH] = {};
        if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) return;
        std::wstring dir(exePath);
        size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) dir.resize(slash + 1);
        std::ifstream f(dir + L"config.json", std::ios::binary);
        if (!f.is_open()) return;
        std::ostringstream ss;
        ss << f.rdbuf();
        std::string raw = ss.str();

        auto applyIfSet = [&](const char* key, std::string& dst) {
            std::string v = readSimpleJsonValue(raw, key);
            if (!v.empty()) dst = v;
        };
        applyIfSet("firebaseHost", cfg.host);
        applyIfSet("firebaseRoot", cfg.rootPath);
        applyIfSet("webApiKey", cfg.webApiKey);
        applyIfSet("discordAppId", cfg.discordAppId);
        applyIfSet("ownerUserId", cfg.ownerUserId);
    }

    static AppConfig load() {
        AppConfig cfg;
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, regPath().c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            readRegString(hKey, L"user_id", cfg.userId);
            readRegString(hKey, L"verified_username", cfg.verifiedUsername);
            readRegString(hKey, L"bio_code", cfg.savedBioCode);
            readRegString(hKey, L"refresh_token", cfg.refreshToken);

            std::string accRaw;
            if (readRegString(hKey, L"saved_accounts", accRaw)) {
                cfg.savedAccounts = deserializeAccounts(accRaw);
            }

            DWORD dw = 0;
            if (readRegDword(hKey, L"bio_verified", dw)) cfg.bioVerified = (dw != 0);
            if (readRegDword(hKey, L"show_chat_box", dw)) cfg.showChatBox = (dw != 0);
            if (readRegDword(hKey, L"discord_rpc_enabled", dw)) cfg.discordRpcEnabled = (dw != 0);

            readRegFloat(hKey, L"ui_scale", cfg.uiScale);
            readRegFloat(hKey, L"opacity", cfg.opacity);
            readRegFloat(hKey, L"chat_offset_x", cfg.chatOffsetX);
            readRegFloat(hKey, L"chat_offset_y", cfg.chatOffsetY);
            readRegFloat(hKey, L"pill_offset_x", cfg.pillOffsetX);
            readRegFloat(hKey, L"pill_offset_y", cfg.pillOffsetY);
            readRegFloat(hKey, L"bio_offset_x", cfg.bioOffsetX);
            readRegFloat(hKey, L"bio_offset_y", cfg.bioOffsetY);
            readRegFloat(hKey, L"mod_log_offset_x", cfg.modLogOffsetX);
            readRegFloat(hKey, L"mod_log_offset_y", cfg.modLogOffsetY);
            readRegFloat(hKey, L"radio_offset_x", cfg.radioOffsetX);
            readRegFloat(hKey, L"radio_offset_y", cfg.radioOffsetY);
            if (readRegDword(hKey, L"radio_collapsed", dw)) cfg.radioCollapsed = (dw != 0);

            RegCloseKey(hKey);
        }

        if (cfg.bioVerified && !cfg.userId.empty()) {
            cfg.upsertSavedAccount(cfg.userId, cfg.verifiedUsername);
        }

        applyLocalJsonConfig(cfg);
        cfg.uiScale = std::clamp(cfg.uiScale, 0.7f, 1.8f);
        cfg.opacity = std::clamp(cfg.opacity, 0.3f, 1.0f);
        return cfg;
    }

    bool save() const {
        HKEY hKey = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, regPath().c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
            return false;
        }
        writeRegString(hKey, L"user_id", userId);
        writeRegString(hKey, L"verified_username", verifiedUsername);
        writeRegString(hKey, L"bio_code", savedBioCode);
        writeRegString(hKey, L"refresh_token", refreshToken);
        writeRegString(hKey, L"saved_accounts", serializeAccounts(savedAccounts));
        writeRegDword(hKey, L"bio_verified", bioVerified ? 1u : 0u);
        writeRegDword(hKey, L"show_chat_box", showChatBox ? 1u : 0u);
        writeRegDword(hKey, L"discord_rpc_enabled", discordRpcEnabled ? 1u : 0u);
        writeRegFloat(hKey, L"ui_scale", uiScale);
        writeRegFloat(hKey, L"opacity", opacity);
        writeRegFloat(hKey, L"chat_offset_x", chatOffsetX);
        writeRegFloat(hKey, L"chat_offset_y", chatOffsetY);
        writeRegFloat(hKey, L"pill_offset_x", pillOffsetX);
        writeRegFloat(hKey, L"pill_offset_y", pillOffsetY);
        writeRegFloat(hKey, L"bio_offset_x", bioOffsetX);
        writeRegFloat(hKey, L"bio_offset_y", bioOffsetY);
        writeRegFloat(hKey, L"mod_log_offset_x", modLogOffsetX);
        writeRegFloat(hKey, L"mod_log_offset_y", modLogOffsetY);
        writeRegFloat(hKey, L"radio_offset_x", radioOffsetX);
        writeRegFloat(hKey, L"radio_offset_y", radioOffsetY);
        writeRegDword(hKey, L"radio_collapsed", radioCollapsed ? 1u : 0u);
        RegCloseKey(hKey);
        return true;
    }
};

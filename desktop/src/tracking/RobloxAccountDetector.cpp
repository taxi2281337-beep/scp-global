#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "RobloxAccountDetector.hpp"
#include <windows.h>
#include <shlobj.h>
#include <fstream>
#include <sstream>
#include <vector>
#include <algorithm>
#include <filesystem>
#include <cstring>

static std::string extractJsonStrField(const std::string& json, const std::string& key) {
    std::string pat = "\"" + key + "\":\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return "";
    pos += pat.size();
    std::string out;
    for (size_t i = pos; i < json.size() && out.size() < 64; ++i) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            out.push_back(json[++i]);
        } else if (json[i] == '"') {
            break;
        } else {
            out.push_back(json[i]);
        }
    }
    return out;
}

static bool isDigitsOnly(const std::string& s) {
    if (s.empty() || s.size() > 16) return false;
    for (unsigned char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

static std::wstring getLocalAppDataPath() {
    wchar_t* path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)) && path) {
        std::wstring res(path);
        CoTaskMemFree(path);
        return res;
    }
    return L"";
}

DetectedRobloxAccount RobloxAccountDetector::detectActiveAccount() {
    DetectedRobloxAccount res;
    std::wstring localApp = getLocalAppDataPath();
    if (localApp.empty()) return res;

    // 1. Основной источник: %LOCALAPPDATA%\Roblox\LocalStorage\appStorage.json
    std::filesystem::path storagePath = std::filesystem::path(localApp) / L"Roblox" / L"LocalStorage" / L"appStorage.json";
    std::error_code ec;
    if (std::filesystem::exists(storagePath, ec)) {
        std::ifstream in(storagePath, std::ios::binary);
        if (in.is_open()) {
            std::ostringstream ss;
            ss << in.rdbuf();
            std::string content = ss.str();

            std::string uid = extractJsonStrField(content, "UserId");
            std::string uname = extractJsonStrField(content, "Username");
            if (isDigitsOnly(uid) && uid != "0" && uid != "-1") {
                res.found = true;
                res.userId = uid;
                res.username = uname;
                return res;
            }
        }
    }

    // 2. Резервный источник: самый свежий лог клиента в %LOCALAPPDATA%\Roblox\logs
    std::filesystem::path logsDir = std::filesystem::path(localApp) / L"Roblox" / L"logs";
    if (std::filesystem::exists(logsDir, ec)) {
        std::filesystem::path newestLog;
        std::filesystem::file_time_type newestTime{};
        bool hasNewest = false;

        for (const auto& entry : std::filesystem::directory_iterator(logsDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            auto name = entry.path().filename().wstring();
            if (name.find(L"Player") == std::wstring::npos || name.find(L".log") == std::wstring::npos) continue;
            auto wt = entry.last_write_time(ec);
            if (!ec && (!hasNewest || wt > newestTime)) {
                newestTime = wt;
                newestLog = entry.path();
                hasNewest = true;
            }
        }

        if (hasNewest) {
            std::ifstream in(newestLog, std::ios::binary);
            if (in.is_open()) {
                std::string chunk(65536, '\0');
                in.read(&chunk[0], (std::streamsize)chunk.size());
                chunk.resize((size_t)in.gcount());

                const char* needles[] = { "userid:", "\"UserId\":\"", "UserId=" };
                for (const char* nd : needles) {
                    size_t p = chunk.find(nd);
                    if (p != std::string::npos) {
                        p += std::strlen(nd);
                        std::string digits;
                        while (p < chunk.size() && chunk[p] >= '0' && chunk[p] <= '9' && digits.size() < 16) {
                            digits.push_back(chunk[p++]);
                        }
                        if (digits.size() >= 4 && digits != "0") {
                            res.found = true;
                            res.userId = digits;
                            return res;
                        }
                    }
                }
            }
        }
    }

    return res;
}

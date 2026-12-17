#pragma once
#include <string>

struct DetectedRobloxAccount {
    bool found = false;
    std::string userId;
    std::string username;
};

class RobloxAccountDetector {
public:
    // Легальное определение активного аккаунта Roblox из локальных файлов клиента (%LOCALAPPDATA%\Roblox)
    static DetectedRobloxAccount detectActiveAccount();
};

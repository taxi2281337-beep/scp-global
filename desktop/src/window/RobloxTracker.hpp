#pragma once
#include <windows.h>

struct RobloxWindowState {
    HWND hwnd = nullptr;
    RECT clientScreenRect = {0, 0, 0, 0};
    bool isRunning = false;
    bool isMinimized = false;
    bool isForeground = false;
    int width = 0;
    int height = 0;
};

class RobloxTracker {
public:
    RobloxWindowState poll(HWND overlayHwnd);
private:
    HWND m_cachedHwnd = nullptr;
    static HWND findRobloxWindow();
};

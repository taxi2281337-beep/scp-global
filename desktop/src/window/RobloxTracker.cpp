#include "RobloxTracker.hpp"
#include <string>

static BOOL CALLBACK EnumRobloxProc(HWND hwnd, LPARAM lParam) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    wchar_t title[256] = {};
    GetWindowTextW(hwnd, title, 255);
    if (wcscmp(title, L"Roblox") == 0) {
        *reinterpret_cast<HWND*>(lParam) = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND RobloxTracker::findRobloxWindow() {
    HWND found = nullptr;
    EnumWindows(EnumRobloxProc, reinterpret_cast<LPARAM>(&found));
    return found;
}

RobloxWindowState RobloxTracker::poll(HWND overlayHwnd) {
    RobloxWindowState st;
    if (!m_cachedHwnd || !IsWindow(m_cachedHwnd)) {
        m_cachedHwnd = findRobloxWindow();
    }
    if (!m_cachedHwnd) return st;

    st.hwnd = m_cachedHwnd;
    st.isRunning = true;
    st.isMinimized = IsIconic(m_cachedHwnd) != FALSE;

    HWND fg = GetForegroundWindow();
    st.isForeground = (fg == m_cachedHwnd || fg == overlayHwnd);

    if (!st.isMinimized) {
        RECT rc = {};
        if (GetClientRect(m_cachedHwnd, &rc)) {
            POINT tl = { rc.left, rc.top };
            POINT br = { rc.right, rc.bottom };
            ClientToScreen(m_cachedHwnd, &tl);
            ClientToScreen(m_cachedHwnd, &br);
            st.clientScreenRect = { tl.x, tl.y, br.x, br.y };
            st.width = br.x - tl.x;
            st.height = br.y - tl.y;
        }
    }
    return st;
}

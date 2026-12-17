#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

class OverlayWindow {
public:
    bool create(HINSTANCE hInst, WNDPROC proc, void* userData);
    void destroy();

    void syncToRect(const RECT& r, bool visible);
    void setClickThrough(bool clickThrough);
    void focusWindow();

    HWND hwnd() const { return m_hwnd; }
    int width() const { return m_width; }
    int height() const { return m_height; }

private:
    HWND m_hwnd = nullptr;
    int m_width = 1280;
    int m_height = 720;
    bool m_clickThrough = true;
    bool m_visible = false;
    RECT m_lastRect = {0, 0, 0, 0};
};

#include "OverlayWindow.hpp"
#include <algorithm>

bool OverlayWindow::create(HINSTANCE hInst, WNDPROC proc, void* userData) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"SCPGlobalOverlayWindow44";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    m_clickThrough = true;
    m_visible = false;
    DWORD exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT;
    m_hwnd = CreateWindowExW(
        exStyle,
        wc.lpszClassName,
        L"SCP Global 4.4 Overlay",
        WS_POPUP,
        100, 100, m_width, m_height,
        nullptr, nullptr, hInst, userData
    );
    if (!m_hwnd) return false;

    ShowWindow(m_hwnd, SW_HIDE);
    return true;
}

void OverlayWindow::destroy() {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void OverlayWindow::syncToRect(const RECT& r, bool visible) {
    if (!m_hwnd) return;
    if (!visible) {
        if (m_visible) {
            ShowWindow(m_hwnd, SW_HIDE);
            m_visible = false;
        }
        return;
    }

    int w = std::max(1, (int)(r.right - r.left));
    int h = std::max(1, (int)(r.bottom - r.top));
    bool rectChanged = (r.left != m_lastRect.left || r.top != m_lastRect.top ||
                        r.right != m_lastRect.right || r.bottom != m_lastRect.bottom);

    if (!m_visible || rectChanged) {
        m_width = w;
        m_height = h;
        m_lastRect = r;
        m_visible = true;
        SetWindowPos(
            m_hwnd, HWND_TOPMOST,
            r.left, r.top, w, h,
            SWP_NOACTIVATE | SWP_SHOWWINDOW
        );
    }
}

void OverlayWindow::setClickThrough(bool clickThrough) {
    if (!m_hwnd || m_clickThrough == clickThrough) return;
    m_clickThrough = clickThrough;
    LONG_PTR ex = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
    if (clickThrough) {
        ex |= (WS_EX_LAYERED | WS_EX_TRANSPARENT);
    } else {
        ex &= ~(WS_EX_LAYERED | WS_EX_TRANSPARENT);
    }
    SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex);
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void OverlayWindow::focusWindow() {
    if (!m_hwnd) return;
    SetForegroundWindow(m_hwnd);
    SetFocus(m_hwnd);
}

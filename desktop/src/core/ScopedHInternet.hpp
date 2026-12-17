#pragma once
#include <windows.h>
#include <winhttp.h>

class ScopedHInternet {
public:
    ScopedHInternet() noexcept = default;
    explicit ScopedHInternet(HINTERNET h) noexcept : m_handle(h) {}
    ~ScopedHInternet() noexcept { reset(); }

    ScopedHInternet(const ScopedHInternet&) = delete;
    ScopedHInternet& operator=(const ScopedHInternet&) = delete;

    ScopedHInternet(ScopedHInternet&& other) noexcept : m_handle(other.m_handle) {
        other.m_handle = nullptr;
    }

    ScopedHInternet& operator=(ScopedHInternet&& other) noexcept {
        if (this != &other) {
            reset();
            m_handle = other.m_handle;
            other.m_handle = nullptr;
        }
        return *this;
    }

    void reset(HINTERNET next = nullptr) noexcept {
        if (m_handle) WinHttpCloseHandle(m_handle);
        m_handle = next;
    }

    HINTERNET get() const noexcept { return m_handle; }
    explicit operator bool() const noexcept { return m_handle != nullptr; }

private:
    HINTERNET m_handle = nullptr;
};

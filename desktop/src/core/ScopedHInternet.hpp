#pragma once
#include <windows.h>
#include <winhttp.h>

namespace scp::core {

// RAII wrapper for WinHTTP HINTERNET handles to guarantee leak-free cleanup on early returns.
class ScopedHInternet {
public:
    ScopedHInternet() noexcept = default;
    explicit ScopedHInternet(HINTERNET handle) noexcept : handle_(handle) {}

    ~ScopedHInternet() noexcept {
        reset();
    }

    ScopedHInternet(const ScopedHInternet&) = delete;
    ScopedHInternet& operator=(const ScopedHInternet&) = delete;

    ScopedHInternet(ScopedHInternet&& other) noexcept : handle_(other.handle_) {
        other.handle_ = nullptr;
    }

    ScopedHInternet& operator=(ScopedHInternet&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    void reset(HINTERNET next = nullptr) noexcept {
        if (handle_ != nullptr) {
            WinHttpCloseHandle(handle_);
        }
        handle_ = next;
    }

    HINTERNET get() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return handle_ != nullptr; }

private:
    HINTERNET handle_ = nullptr;
};

} // namespace scp::core

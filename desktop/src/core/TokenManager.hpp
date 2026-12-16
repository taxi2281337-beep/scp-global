#pragma once
#include <chrono>
#include <functional>
#include <mutex>
#include <string>

namespace scp::core {

struct AuthTokens {
    std::string idToken;
    std::string refreshToken;
    std::string authUid;
    long long expiresInSec = 3600;
};

// Thread-safe Firebase token lifecycle manager with automatic pre-expiry refresh.
class TokenManager {
public:
    using SignUpFn = std::function<bool(AuthTokens& outTokens)>;
    using RefreshFn = std::function<bool(const std::string& refreshToken, AuthTokens& outTokens)>;

    TokenManager(SignUpFn signUpFn, RefreshFn refreshFn)
        : signUpFn_(std::move(signUpFn)), refreshFn_(std::move(refreshFn)) {}

    void seedRefreshToken(std::string refreshToken) {
        std::lock_guard<std::mutex> lock(mutex_);
        refreshToken_ = std::move(refreshToken);
    }

    std::string getValidIdToken(bool forceRefresh = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto now = nowUnixSec();
        if (!forceRefresh && !idToken_.empty() && now < (expiresAtSec_ - kRefreshMarginSec)) {
            return idToken_;
        }

        AuthTokens next{};
        if (!refreshToken_.empty() && refreshFn_ && refreshFn_(refreshToken_, next) && !next.idToken.empty()) {
            applyTokensLocked(next, now);
            return idToken_;
        }
        if (signUpFn_ && signUpFn_(next) && !next.idToken.empty()) {
            applyTokensLocked(next, now);
            return idToken_;
        }
        return idToken_;
    }

    std::string authUid() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return authUid_;
    }

    std::string refreshToken() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return refreshToken_;
    }

private:
    static constexpr long long kRefreshMarginSec = 300;

    static long long nowUnixSec() {
        using namespace std::chrono;
        return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
    }

    void applyTokensLocked(const AuthTokens& next, long long now) {
        idToken_ = next.idToken;
        if (!next.refreshToken.empty()) refreshToken_ = next.refreshToken;
        if (!next.authUid.empty()) authUid_ = next.authUid;
        expiresAtSec_ = now + (next.expiresInSec > 60 ? next.expiresInSec : 3600);
    }

    mutable std::mutex mutex_;
    SignUpFn signUpFn_;
    RefreshFn refreshFn_;
    std::string idToken_;
    std::string refreshToken_;
    std::string authUid_;
    long long expiresAtSec_ = 0;
};

} // namespace scp::core

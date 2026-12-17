#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>
#include <chrono>
#include <windows.h>
#include "tracking/DxgiScreenCapture.hpp"

struct TrackedNameplate {
    float x = 0.0f;
    float y = 0.0f;
    float width = 90.0f;
    float height = 20.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    std::chrono::steady_clock::time_point lastCaptureTime;
    bool valid = false;

    bool templateLocked = false;
    int missCount = 0;
    int tplW = 0;
    int tplH = 0;
    std::vector<float> tplData;
};

struct NameplateSample {
    float x = 0.0f;
    float y = 0.0f;
    float opticalScale = 1.0f;
    bool found = false;
};

struct OcrExcludeBox {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

class ScreenOcrTracker {
public:
    ScreenOcrTracker(int ocrIntervalMs);
    ~ScreenOcrTracker();

    void start();
    void stop();

    void setEnabled(bool enabled);
    bool isEnabled() const { return m_enabled.load(); }

    void updateTargetRect(RECT screenRect, bool active);
    void setExcludeBox(OcrExcludeBox box);
    void setTrackedNames(const std::vector<std::string>& names);
    void setRosterNames(const std::vector<std::string>& names);
    void wakeUp();

    NameplateSample getNameplate(const std::string& username) const;
    bool getLastKnownPosition(const std::string& username, float& outX, float& outY, float& outScale) const;
    bool isEngineReady() const { return m_engineReady.load(); }

    void setHotbarCheckEnabled(bool enabled) { m_hotbarCheckEnabled.store(enabled); }
    bool isHotbarRadioKnown() const { return m_hotbarRadioKnown.load(); }
    bool isRadioInHotbar() const { return m_hotbarHasRadio.load(); }

private:
    int m_ocrIntervalMs;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_enabled{true};
    std::atomic<bool> m_engineReady{false};
    std::atomic<bool> m_hotbarCheckEnabled{true};
    std::atomic<bool> m_hotbarRadioKnown{false};
    std::atomic<bool> m_hotbarHasRadio{false};
    std::thread m_ocrThread;
    std::thread m_fastThread;

    DxgiScreenCapture m_dxgiCap;

    mutable std::mutex m_mutex;
    std::condition_variable m_wakeCv;
    RECT m_targetRect = {0, 0, 0, 0};
    OcrExcludeBox m_excludeBox{};
    bool m_active = false;
    std::vector<std::string> m_trackedNames;
    std::unordered_map<std::string, TrackedNameplate> m_positions;

    void ocrWorkerLoop();
    void fastTrackLoop();
    bool captureRectHybrid(const RECT& screenRect, std::vector<uint8_t>& outBgra, int& outW, int& outH, bool allowGdiFallback);

    static std::string normalizeName(const std::string& s);
    static int editDistance(const std::string& a, const std::string& b);
    static bool isNameMatch(const std::string& normLine, const std::string& targetNorm);
    static bool extractNormalizedTemplate(
        const uint8_t* bgra, int imgW, int imgH,
        int boxLeft, int boxTop, int boxW, int boxH,
        int& outTplW, int& outTplH, std::vector<float>& outData
    );
};

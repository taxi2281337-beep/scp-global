#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ScreenOcrTracker.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

using namespace winrt;
using namespace winrt::Windows::Graphics::Imaging;
using namespace winrt::Windows::Media::Ocr;
using namespace winrt::Windows::Storage::Streams;

static std::string wideToUtf8Ocr(const std::wstring& w) {
    if (w.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(len, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], len, nullptr, nullptr);
    return s;
}

static inline float bgraToLuma(const uint8_t* px) {
    return 0.114f * px[0] + 0.587f * px[1] + 0.299f * px[2];
}

// Аварийный GDI-фоллбэк (используется ТОЛЬКО если DXGI Desktop Duplication недоступен на ПК)
static bool captureGdiFallback(const RECT& rc, std::vector<uint8_t>& outBgra, int& outW, int& outH) {
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 8 || h < 8) return false;

    HDC hScreen = GetDC(nullptr);
    if (!hScreen) return false;
    HDC hMem = CreateCompatibleDC(hScreen);
    if (!hMem) { ReleaseDC(nullptr, hScreen); return false; }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pBits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hMem, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
    bool ok = false;
    if (hBmp && pBits) {
        HGDIOBJ oldObj = SelectObject(hMem, hBmp);
        if (BitBlt(hMem, 0, 0, w, h, hScreen, rc.left, rc.top, SRCCOPY)) {
            outBgra.resize((size_t)w * (size_t)h * 4);
            std::memcpy(outBgra.data(), pBits, outBgra.size());
            outW = w;
            outH = h;
            ok = true;
        }
        SelectObject(hMem, oldObj);
        DeleteObject(hBmp);
    }
    DeleteDC(hMem);
    ReleaseDC(nullptr, hScreen);
    return ok;
}

ScreenOcrTracker::ScreenOcrTracker(int ocrIntervalMs)
    : m_ocrIntervalMs(std::clamp(ocrIntervalMs, 180, 1000)) {}

ScreenOcrTracker::~ScreenOcrTracker() {
    stop();
}

void ScreenOcrTracker::start() {
    if (m_running.exchange(true)) return;
    m_ocrThread = std::thread(&ScreenOcrTracker::ocrWorkerLoop, this);
    m_fastThread = std::thread(&ScreenOcrTracker::fastTrackLoop, this);
}

void ScreenOcrTracker::stop() {
    m_running = false;
    m_wakeCv.notify_all();
    if (m_fastThread.joinable()) m_fastThread.join();
    if (m_ocrThread.joinable()) m_ocrThread.join();
}

void ScreenOcrTracker::setEnabled(bool enabled) {
    m_enabled.store(enabled);
    if (enabled) m_wakeCv.notify_all();
}

void ScreenOcrTracker::wakeUp() {
    m_wakeCv.notify_all();
}

void ScreenOcrTracker::updateTargetRect(RECT screenRect, bool active) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_targetRect = screenRect;
    m_active = active;
}

void ScreenOcrTracker::setExcludeBox(OcrExcludeBox box) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_excludeBox = box;
}

void ScreenOcrTracker::setTrackedNames(const std::vector<std::string>& names) {
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_trackedNames != names) {
            m_trackedNames = names;
            notify = !names.empty();
        }
    }
    if (notify) m_wakeCv.notify_all();
}

void ScreenOcrTracker::setRosterNames(const std::vector<std::string>&) {
    // 0% нагрузки в простое: трекаем ТОЛЬКО пока есть активные баблы
}

bool ScreenOcrTracker::captureRectHybrid(const RECT& screenRect, std::vector<uint8_t>& outBgra, int& outW, int& outH, bool allowGdiFallback) {
    if (m_dxgiCap.captureRegion(screenRect, outBgra, outW, outH)) {
        return true;
    }
    if (allowGdiFallback) {
        return captureGdiFallback(screenRect, outBgra, outW, outH);
    }
    return false;
}

std::string ScreenOcrTracker::normalizeName(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (std::isalnum(c)) out.push_back((char)std::tolower(c));
    }
    return out;
}

int ScreenOcrTracker::editDistance(const std::string& a, const std::string& b) {
    const size_t m = a.size(), n = b.size();
    if (m == 0) return (int)n;
    if (n == 0) return (int)m;
    std::vector<int> dp(n + 1);
    for (size_t j = 0; j <= n; ++j) dp[j] = (int)j;
    for (size_t i = 1; i <= m; ++i) {
        int prev = dp[0];
        dp[0] = (int)i;
        for (size_t j = 1; j <= n; ++j) {
            int temp = dp[j];
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            dp[j] = (std::min)({ dp[j] + 1, dp[j - 1] + 1, prev + cost });
            prev = temp;
        }
    }
    return dp[n];
}

bool ScreenOcrTracker::isNameMatch(const std::string& normLine, const std::string& targetNorm) {
    if (targetNorm.size() < 3 || normLine.size() < 3) return false;
    if (normLine.find(targetNorm) != std::string::npos) return true;
    if (normLine.size() >= 4 && targetNorm.find(normLine) != std::string::npos) return true;

    int lenDiff = std::abs((int)normLine.size() - (int)targetNorm.size());
    if (targetNorm.size() >= 5 && lenDiff <= 2) {
        int maxErr = (targetNorm.size() >= 8) ? 2 : 1;
        if (editDistance(normLine, targetNorm) <= maxErr) return true;
    }
    return false;
}

bool ScreenOcrTracker::extractNormalizedTemplate(
    const uint8_t* bgra, int imgW, int imgH,
    int boxLeft, int boxTop, int boxW, int boxH,
    int& outTplW, int& outTplH, std::vector<float>& outData)
{
    int x0 = std::clamp(boxLeft, 0, (std::max)(0, imgW - 1));
    int y0 = std::clamp(boxTop, 0, (std::max)(0, imgH - 1));
    int x1 = std::clamp(boxLeft + boxW, x0 + 1, imgW);
    int y1 = std::clamp(boxTop + boxH, y0 + 1, imgH);

    int tw = (x1 - x0) / 2;
    int th = (y1 - y0) / 2;
    if (tw < 8 || th < 4) return false;
    if (tw > 72) {
        int trim = (tw - 72) / 2;
        x0 += trim * 2;
        tw = 72;
    }
    if (th > 16) th = 16;

    int n = tw * th;
    std::vector<float> vals((size_t)n, 0.0f);
    double sum = 0.0;
    for (int ty = 0; ty < th; ++ty) {
        int sy = y0 + ty * 2;
        for (int tx = 0; tx < tw; ++tx) {
            int sx = x0 + tx * 2;
            const uint8_t* p00 = bgra + ((size_t)sy * imgW + sx) * 4;
            const uint8_t* p10 = bgra + ((size_t)sy * imgW + (std::min)(sx + 1, imgW - 1)) * 4;
            const uint8_t* p01 = bgra + ((size_t)(std::min)(sy + 1, imgH - 1) * imgW + sx) * 4;
            const uint8_t* p11 = bgra + ((size_t)(std::min)(sy + 1, imgH - 1) * imgW + (std::min)(sx + 1, imgW - 1)) * 4;
            float v = 0.25f * (bgraToLuma(p00) + bgraToLuma(p10) + bgraToLuma(p01) + bgraToLuma(p11));
            vals[(size_t)ty * tw + tx] = v;
            sum += v;
        }
    }

    float mean = (float)(sum / n);
    double sumSq = 0.0;
    for (int i = 0; i < n; ++i) {
        vals[i] -= mean;
        sumSq += (double)vals[i] * vals[i];
    }
    if (sumSq < (double)n * 22.0) return false;

    float invNorm = 1.0f / (float)std::sqrt(sumSq);
    for (int i = 0; i < n; ++i) {
        vals[i] *= invNorm;
    }

    outTplW = tw;
    outTplH = th;
    outData = std::move(vals);
    return true;
}

NameplateSample ScreenOcrTracker::getNameplate(const std::string& username) const {
    NameplateSample sample;
    if (!m_enabled.load()) return sample;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_positions.find(normalizeName(username));
    if (it == m_positions.end() || !it->second.valid) return sample;

    float ageSec = std::chrono::duration<float>(
        std::chrono::steady_clock::now() - it->second.lastCaptureTime).count();
    if (ageSec > 1.6f) return sample;

    // Короткое опережение кадра (до 45 мс) для 60 FPS плавности без перелётов
    float predDt = (std::min)(ageSec, 0.045f);
    sample.x = it->second.x + it->second.vx * predDt;
    sample.y = it->second.y + it->second.vy * predDt;
    sample.opticalScale = std::clamp(it->second.height / 21.0f, 0.65f, 1.25f);
    sample.found = true;
    return sample;
}

bool ScreenOcrTracker::getLastKnownPosition(const std::string& username, float& outX, float& outY, float& outScale) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_positions.find(normalizeName(username));
    if (it == m_positions.end() || !it->second.valid) return false;
    outX = it->second.x;
    outY = it->second.y;
    outScale = std::clamp(it->second.height / 21.0f, 0.72f, 1.20f);
    return true;
}

// =========================================================================
// ПОТОК 1: 60 FPS Ultrawide-ready DXGI ZNCC-трекер (3-этапная пирамида)
// =========================================================================
void ScreenOcrTracker::fastTrackLoop() {
    struct TargetJob {
        std::string key;
        float x, y, w, h, vx, vy;
        int tplW, tplH;
        std::vector<float> tplData;
        std::chrono::steady_clock::time_point lastTime;
    };

    std::vector<uint8_t> roiBgra;
    std::vector<float> luma;

    while (m_running) {
        if (!m_enabled.load()) {
            std::unique_lock<std::mutex> ul(m_mutex);
            m_wakeCv.wait_for(ul, std::chrono::milliseconds(100));
            continue;
        }

        auto tickStart = std::chrono::steady_clock::now();

        RECT rc{};
        bool active = false;
        std::vector<TargetJob> jobs;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            rc = m_targetRect;
            active = m_active;
            if (active && !m_trackedNames.empty()) {
                for (const auto& name : m_trackedNames) {
                    std::string key = normalizeName(name);
                    auto it = m_positions.find(key);
                    if (it != m_positions.end() && it->second.valid && it->second.templateLocked && !it->second.tplData.empty()) {
                        jobs.push_back({
                            key,
                            it->second.x, it->second.y, it->second.width, it->second.height,
                            it->second.vx, it->second.vy,
                            it->second.tplW, it->second.tplH,
                            it->second.tplData,
                            it->second.lastCaptureTime
                        });
                    }
                }
            }
        }

        if (!active || jobs.empty()) {
            std::unique_lock<std::mutex> ul(m_mutex);
            m_wakeCv.wait_for(ul, std::chrono::milliseconds(60));
            continue;
        }

        int clientW = rc.right - rc.left;
        int clientH = rc.bottom - rc.top;

        if (clientW > 120 && clientH > 120) {
            // Адаптивный коридор поиска под разрешение (на 2560x1080 -> ±256x130px!)
            int padX = std::clamp(clientW / 10, 140, 260);
            int padY = std::clamp(clientH / 8, 80, 140);

            for (const auto& job : jobs) {
                auto nowCap = std::chrono::steady_clock::now();
                float dtPred = std::clamp(
                    std::chrono::duration<float>(nowCap - job.lastTime).count(), 0.0f, 0.05f);

                float predCx = job.x + job.vx * dtPred;
                float predTop = job.y + job.vy * dtPred;

                int fullTplW = job.tplW * 2;
                int fullTplH = job.tplH * 2;

                int roiLeft   = std::clamp((int)(predCx - fullTplW * 0.5f) - padX, 0, (std::max)(0, clientW - fullTplW - 2));
                int roiTop    = std::clamp((int)predTop - padY, 0, (std::max)(0, clientH - fullTplH - 2));
                int roiRight  = std::clamp((int)(predCx + fullTplW * 0.5f) + padX, roiLeft + fullTplW + 2, clientW);
                int roiBottom = std::clamp((int)(predTop + fullTplH) + padY, roiTop + fullTplH + 2, clientH);

                RECT screenRoi{
                    rc.left + roiLeft,
                    rc.top + roiTop,
                    rc.left + roiRight,
                    rc.top + roiBottom
                };

                int roiW = 0, roiH = 0;
                if (!captureRectHybrid(screenRoi, roiBgra, roiW, roiH, false)) {
                    continue;
                }
                auto capTime = std::chrono::steady_clock::now();

                int dw = roiW / 2;
                int dh = roiH / 2;
                int tw = job.tplW;
                int th = job.tplH;
                if (dw <= tw || dh <= th) continue;

                const uint8_t* raw = roiBgra.data();
                luma.resize((size_t)dw * dh);
                for (int y = 0; y < dh; ++y) {
                    int sy = y * 2;
                    for (int x = 0; x < dw; ++x) {
                        int sx = x * 2;
                        const uint8_t* p00 = raw + ((size_t)sy * roiW + sx) * 4;
                        const uint8_t* p10 = raw + ((size_t)sy * roiW + sx + 1) * 4;
                        const uint8_t* p01 = raw + ((size_t)(sy + 1) * roiW + sx) * 4;
                        const uint8_t* p11 = raw + ((size_t)(sy + 1) * roiW + sx + 1) * 4;
                        luma[(size_t)y * dw + x] = 0.25f * (bgraToLuma(p00) + bgraToLuma(p10) + bgraToLuma(p01) + bgraToLuma(p11));
                    }
                }

                const int n = tw * th;
                const float invN = 1.0f / (float)n;
                const float minVar = (float)n * 18.0f;

                auto evalZncc = [&](int ox, int oy) -> float {
                    float dot = 0.0f, sumP = 0.0f, sumP2 = 0.0f;
                    const float* tplPtr = job.tplData.data();
                    for (int ty = 0; ty < th; ++ty) {
                        const float* row = luma.data() + (size_t)(oy + ty) * dw + ox;
                        for (int tx = 0; tx < tw; ++tx) {
                            float p = row[tx];
                            dot += (*tplPtr++) * p;
                            sumP += p;
                            sumP2 += p * p;
                        }
                    }
                    float denom2 = sumP2 - (sumP * sumP) * invN;
                    if (denom2 < minVar) return -1.0f;
                    return dot / std::sqrt(denom2);
                };

                int maxOx = dw - tw;
                int maxOy = dh - th;

                // Этап 1: грубый поиск (шаг 6 -> покрывает широкий коридор за 0.3мс)
                float bestScore = -1.0f;
                int bestOx = 0, bestOy = 0;
                for (int oy = 0; oy <= maxOy; oy += 6) {
                    for (int ox = 0; ox <= maxOx; ox += 6) {
                        float sc = evalZncc(ox, oy);
                        if (sc > bestScore) {
                            bestScore = sc;
                            bestOx = ox;
                            bestOy = oy;
                        }
                    }
                }

                // Этап 2: средний поиск (шаг 2 вокруг лучшей точки ±6)
                int mMinX = (std::max)(0, bestOx - 6);
                int mMaxX = (std::min)(maxOx, bestOx + 6);
                int mMinY = (std::max)(0, bestOy - 6);
                int mMaxY = (std::min)(maxOy, bestOy + 6);
                for (int oy = mMinY; oy <= mMaxY; oy += 2) {
                    for (int ox = mMinX; ox <= mMaxX; ox += 2) {
                        float sc = evalZncc(ox, oy);
                        if (sc > bestScore) {
                            bestScore = sc;
                            bestOx = ox;
                            bestOy = oy;
                        }
                    }
                }

                // Этап 3: точный поиск (шаг 1 вокруг лучшей точки ±2)
                int fMinX = (std::max)(0, bestOx - 2);
                int fMaxX = (std::min)(maxOx, bestOx + 2);
                int fMinY = (std::max)(0, bestOy - 2);
                int fMaxY = (std::min)(maxOy, bestOy + 2);
                for (int oy = fMinY; oy <= fMaxY; ++oy) {
                    for (int ox = fMinX; ox <= fMaxX; ++ox) {
                        float sc = evalZncc(ox, oy);
                        if (sc > bestScore) {
                            bestScore = sc;
                            bestOx = ox;
                            bestOy = oy;
                        }
                    }
                }

                float subX = (float)bestOx;
                float subY = (float)bestOy;
                if (bestScore >= 0.52f) {
                    if (bestOx > 0 && bestOx < maxOx) {
                        float sl = evalZncc(bestOx - 1, bestOy);
                        float sr = evalZncc(bestOx + 1, bestOy);
                        float d = (sl - 2.0f * bestScore + sr);
                        if (std::abs(d) > 1e-4f) subX += std::clamp(0.5f * (sl - sr) / d, -0.5f, 0.5f);
                    }
                    if (bestOy > 0 && bestOy < maxOy) {
                        float su = evalZncc(bestOx, bestOy - 1);
                        float sd = evalZncc(bestOx, bestOy + 1);
                        float d = (su - 2.0f * bestScore + sd);
                        if (std::abs(d) > 1e-4f) subY += std::clamp(0.5f * (su - sd) / d, -0.5f, 0.5f);
                    }
                }

                bool needOcrWake = false;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    auto it = m_positions.find(job.key);
                    if (it != m_positions.end()) {
                        if (bestScore >= 0.52f) {
                            float newCx = (float)roiLeft + (subX + tw * 0.5f) * 2.0f;
                            float newTop = (float)roiTop + subY * 2.0f;
                            float dt = std::chrono::duration<float>(capTime - it->second.lastCaptureTime).count();
                            if (dt > 0.005f && dt < 0.25f) {
                                float rawVx = std::clamp((newCx - it->second.x) / dt, -3000.0f, 3000.0f);
                                float rawVy = std::clamp((newTop - it->second.y) / dt, -3000.0f, 3000.0f);
                                it->second.vx = it->second.vx * 0.30f + rawVx * 0.70f;
                                it->second.vy = it->second.vy * 0.30f + rawVy * 0.70f;
                            }
                            it->second.x = newCx;
                            it->second.y = newTop;
                            it->second.lastCaptureTime = capTime;
                            it->second.missCount = 0;
                        } else {
                            it->second.missCount++;
                            if (it->second.missCount >= 3) {
                                it->second.templateLocked = false;
                                needOcrWake = true;
                            }
                        }
                    }
                }
                if (needOcrWake) m_wakeCv.notify_all();
            }
        }

        auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - tickStart).count();
        if (elapsedMs < 16) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16 - elapsedMs));
        }
    }
}

// =========================================================================
// ПОТОК 2: Чёткий OCR (до 1920px с 2x2 усреднением + мгновенное пробуждение)
// =========================================================================
void ScreenOcrTracker::ocrWorkerLoop() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    OcrEngine engine = nullptr;
    try {
        engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (engine) m_engineReady = true;
    } catch (...) {
        m_engineReady = false;
        return;
    }

    std::vector<uint8_t> fullBgra;
    std::vector<uint8_t> downBgra;
    std::vector<uint8_t> hotbarBgra;
    auto lastHotbarScan = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    int hotbarMissStreak = 0;

    while (m_running) {
        auto startTick = std::chrono::steady_clock::now();

        RECT rc = {};
        OcrExcludeBox exBox{};
        bool active = false;
        std::vector<std::string> speakerNames;
        bool hasUnlockedSpeaker = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            rc = m_targetRect;
            exBox = m_excludeBox;
            active = m_active;
            speakerNames = m_trackedNames;
            for (const auto& s : speakerNames) {
                auto it = m_positions.find(normalizeName(s));
                if (it == m_positions.end() || !it->second.valid || !it->second.templateLocked) {
                    hasUnlockedSpeaker = true;
                    break;
                }
            }
        }

        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;

        // 1. Ультралёгкая проверка нижнего хотбара на наличие [Radio] (работает, только если сервер без InvAPI)
        if (active && engine && m_hotbarCheckEnabled.load() && w > 300 && h > 240) {
            auto sinceHbMs = std::chrono::duration_cast<std::chrono::milliseconds>(startTick - lastHotbarScan).count();
            if (sinceHbMs >= 1100) {
                lastHotbarScan = startTick;
                int hbLeft   = rc.left + (int)(w * 0.22f);
                int hbRight  = rc.left + (int)(w * 0.78f);
                int hbTop    = rc.top  + (int)(h * 0.885f);
                int hbBottom = rc.bottom;
                RECT hbRc{ hbLeft, hbTop, hbRight, hbBottom };
                int hbw = 0, hbh = 0;
                if (captureRectHybrid(hbRc, hotbarBgra, hbw, hbh, false) && hbw > 40 && hbh > 20) {
                    try {
                        DataWriter writer;
                        writer.WriteBytes(array_view<const uint8_t>(hotbarBgra.data(), hotbarBgra.data() + hotbarBgra.size()));
                        IBuffer ibuf = writer.DetachBuffer();
                        SoftwareBitmap sb = SoftwareBitmap::CreateCopyFromBuffer(
                            ibuf, BitmapPixelFormat::Bgra8, hbw, hbh, BitmapAlphaMode::Premultiplied);
                        OcrResult hbRes = engine.RecognizeAsync(sb).get();
                        bool seenRadio = false;
                        for (auto const& line : hbRes.Lines()) {
                            std::string norm = normalizeName(wideToUtf8Ocr(line.Text().c_str()));
                            if (norm.find("radio") != std::string::npos || norm.find("radlo") != std::string::npos) {
                                seenRadio = true;
                                break;
                            }
                        }
                        if (seenRadio) {
                            hotbarMissStreak = 0;
                            m_hotbarHasRadio.store(true);
                            m_hotbarRadioKnown.store(true);
                        } else {
                            ++hotbarMissStreak;
                            if (hotbarMissStreak >= 2) {
                                m_hotbarHasRadio.store(false);
                                m_hotbarRadioKnown.store(true);
                            }
                        }
                    } catch (...) {}
                }
            }
        }

        // 2. Полноэкранный OCR спит до мгновенного сигнала wakeUp(), если никто не говорит
        if (!m_enabled.load() || !active || !engine || speakerNames.empty()) {
            std::unique_lock<std::mutex> ul(m_mutex);
            m_wakeCv.wait_for(ul, std::chrono::milliseconds(160));
            continue;
        }

        if (w > 120 && h > 120) {
            int cropTop = (int)(h * 0.055f);
            int cropBottom = (int)(h * 0.91f);
            RECT cropScreenRc{ rc.left, rc.top + cropTop, rc.right, rc.top + cropBottom };

            std::unordered_map<std::string, std::pair<float, float>> snapBeforeOcr;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                for (const auto& kv : m_positions) {
                    if (kv.second.valid) {
                        snapBeforeOcr[kv.first] = {kv.second.x, kv.second.y};
                    }
                }
            }

            int srcW = 0, srcH = 0;
            if (captureRectHybrid(cropScreenRc, fullBgra, srcW, srcH, true) && srcW > 64 && srcH > 64) {
                auto captureTime = std::chrono::steady_clock::now();

                // Сохраняем чёткость на ультрашироких экранах (2560x1080): потолок 1920px + 2x2 усреднение (без потери штрихов букв!)
                int ocrW = srcW;
                int ocrH = srcH;
                float invScale = 1.0f;
                const uint8_t* ocrPtr = fullBgra.data();

                if (srcW > 1920) {
                    invScale = (float)srcW / 1920.0f;
                    ocrW = 1920;
                    ocrH = (std::max)(64, (int)std::round((float)srcH / invScale));
                    downBgra.resize((size_t)ocrW * (size_t)ocrH * 4);
                    for (int y = 0; y < ocrH; ++y) {
                        int sy0 = (std::min)(srcH - 1, (int)(y * invScale));
                        int sy1 = (std::min)(srcH - 1, sy0 + 1);
                        const uint8_t* r0 = fullBgra.data() + (size_t)sy0 * srcW * 4;
                        const uint8_t* r1 = fullBgra.data() + (size_t)sy1 * srcW * 4;
                        uint8_t* dstRow = downBgra.data() + (size_t)y * ocrW * 4;
                        for (int x = 0; x < ocrW; ++x) {
                            int sx0 = (std::min)(srcW - 1, (int)(x * invScale));
                            int sx1 = (std::min)(srcW - 1, sx0 + 1);
                            const uint8_t* p00 = r0 + (size_t)sx0 * 4;
                            const uint8_t* p10 = r0 + (size_t)sx1 * 4;
                            const uint8_t* p01 = r1 + (size_t)sx0 * 4;
                            const uint8_t* p11 = r1 + (size_t)sx1 * 4;
                            uint8_t* d = dstRow + (size_t)x * 4;
                            d[0] = (uint8_t)(((int)p00[0] + p10[0] + p01[0] + p11[0]) >> 2);
                            d[1] = (uint8_t)(((int)p00[1] + p10[1] + p01[1] + p11[1]) >> 2);
                            d[2] = (uint8_t)(((int)p00[2] + p10[2] + p01[2] + p11[2]) >> 2);
                            d[3] = 255;
                        }
                    }
                    ocrPtr = downBgra.data();
                }

                try {
                    size_t byteCount = (size_t)ocrW * (size_t)ocrH * 4;
                    DataWriter writer;
                    writer.WriteBytes(array_view<const uint8_t>(ocrPtr, ocrPtr + byteCount));
                    IBuffer ibuf = writer.DetachBuffer();

                    SoftwareBitmap sb = SoftwareBitmap::CreateCopyFromBuffer(
                        ibuf, BitmapPixelFormat::Bgra8, ocrW, ocrH, BitmapAlphaMode::Premultiplied);

                    OcrResult ocrRes = engine.RecognizeAsync(sb).get();

                    std::vector<std::string> normTargets;
                    normTargets.reserve(speakerNames.size());
                    for (const auto& n : speakerNames) normTargets.push_back(normalizeName(n));

                    bool lockedAny = false;
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        for (auto const& line : ocrRes.Lines()) {
                            std::string lineUtf8 = wideToUtf8Ocr(line.Text().c_str());
                            std::string normLine = normalizeName(lineUtf8);
                            if (normLine.size() < 3) continue;

                            float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
                            for (auto const& word : line.Words()) {
                                auto br = word.BoundingRect();
                                minX = (std::min)(minX, br.X);
                                minY = (std::min)(minY, br.Y);
                                maxX = (std::max)(maxX, br.X + br.Width);
                                maxY = (std::max)(maxY, br.Y + br.Height);
                            }
                            if (maxX <= minX) continue;

                            float ocrLeft   = minX * invScale;
                            float ocrTop    = minY * invScale + (float)cropTop;
                            float ocrWidth  = (maxX - minX) * invScale;
                            float ocrHeight = (std::max)(10.0f, (maxY - minY) * invScale);
                            float cx = ocrLeft + ocrWidth * 0.5f;
                            float ty = ocrTop;

                            if (cx > (float)w * 0.74f && ty < (float)h * 0.40f) continue;

                            if (cx >= exBox.left - 10.0f && cx <= exBox.right + 10.0f &&
                                ty >= exBox.top - 10.0f && ty <= exBox.bottom + 10.0f) {
                                continue;
                            }

                            for (const auto& targetNorm : normTargets) {
                                if (!isNameMatch(normLine, targetNorm)) continue;

                                auto& slot = m_positions[targetNorm];
                                bool fastMovedSinceCapture = slot.valid && slot.templateLocked && (slot.lastCaptureTime > captureTime);

                                if (!fastMovedSinceCapture) {
                                    slot.x = cx;
                                    slot.y = ty;
                                    slot.width = ocrWidth;
                                    slot.height = ocrHeight;
                                    slot.vx = 0.0f;
                                    slot.vy = 0.0f;
                                    slot.lastCaptureTime = captureTime;
                                    slot.valid = true;
                                } else {
                                    auto snapIt = snapBeforeOcr.find(targetNorm);
                                    if (snapIt != snapBeforeOcr.end()) {
                                        float errX = cx - snapIt->second.first;
                                        float errY = ty - snapIt->second.second;
                                        float errDist = std::hypot(errX, errY);
                                        if (errDist < 120.0f) {
                                            slot.x += errX * 0.85f;
                                            slot.y += errY * 0.85f;
                                        } else {
                                            slot.x = cx;
                                            slot.y = ty;
                                            slot.vx = 0.0f;
                                            slot.vy = 0.0f;
                                            slot.lastCaptureTime = captureTime;
                                        }
                                    }
                                    slot.width = slot.width * 0.5f + ocrWidth * 0.5f;
                                    slot.height = slot.height * 0.6f + ocrHeight * 0.4f;
                                }

                                int padBox = 4;
                                int bx = (int)std::floor(ocrLeft) - padBox;
                                int by = (int)std::floor(ocrTop) - cropTop - padBox;
                                int bw = (int)std::ceil(ocrWidth) + padBox * 2;
                                int bh = (int)std::ceil(ocrHeight) + padBox * 2;

                                int tw = 0, th = 0;
                                std::vector<float> tdata;
                                if (extractNormalizedTemplate(fullBgra.data(), srcW, srcH, bx, by, bw, bh, tw, th, tdata)) {
                                    slot.tplW = tw;
                                    slot.tplH = th;
                                    slot.tplData = std::move(tdata);
                                    slot.templateLocked = true;
                                    slot.missCount = 0;
                                    lockedAny = true;
                                }
                            }
                        }
                    }
                    if (lockedAny) m_wakeCv.notify_all();
                } catch (...) {
                }
            }
        }

        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startTick).count();
        int sleepTarget = hasUnlockedSpeaker ? 150 : 750;
        if (elapsed < sleepTarget) {
            std::unique_lock<std::mutex> ul(m_mutex);
            m_wakeCv.wait_for(ul, std::chrono::milliseconds(sleepTarget - elapsed));
        }
    }

    winrt::uninit_apartment();
}

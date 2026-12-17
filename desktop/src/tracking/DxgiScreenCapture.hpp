#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <vector>
#include <cstdint>
#include <mutex>

// Быстрый GPU-захват через DXGI Desktop Duplication (без GDI BitBlt и без просадки FPS в Roblox)
class DxgiScreenCapture {
public:
    DxgiScreenCapture() = default;
    ~DxgiScreenCapture();

    // Копирует только нужный прямоугольник экрана (в координатах рабочего стола) в BGRA8 буфер
    bool captureRegion(const RECT& screenRect, std::vector<uint8_t>& outBgra, int& outW, int& outH);
    bool isUsingDxgi() const { return m_dxgiReady; }

private:
    std::mutex m_mutex;
    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_ctx;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> m_dupl;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_lastDesktop;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_staging;

    RECT m_outputRect{0, 0, 0, 0};
    int m_desktopW = 0;
    int m_desktopH = 0;
    int m_stagingW = 0;
    int m_stagingH = 0;
    bool m_dxgiReady = false;
    bool m_hasFrame = false;
    int m_initCooldown = 0;

    bool initForPoint(POINT pt);
    void releaseDxgi();
    bool ensureStaging(int w, int h);
};

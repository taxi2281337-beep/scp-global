#include "DxgiScreenCapture.hpp"
#include <algorithm>
#include <cstring>

using Microsoft::WRL::ComPtr;

DxgiScreenCapture::~DxgiScreenCapture() {
    std::lock_guard<std::mutex> lock(m_mutex);
    releaseDxgi();
}

void DxgiScreenCapture::releaseDxgi() {
    m_staging.Reset();
    m_lastDesktop.Reset();
    m_dupl.Reset();
    m_ctx.Reset();
    m_device.Reset();
    m_stagingW = m_stagingH = 0;
    m_desktopW = m_desktopH = 0;
    m_dxgiReady = false;
    m_hasFrame = false;
}

bool DxgiScreenCapture::initForPoint(POINT pt) {
    releaseDxgi();

    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
        &m_device, nullptr, &m_ctx
    );
    if (FAILED(hr) || !m_device || !m_ctx) return false;

    ComPtr<IDXGIDevice> dxgiDev;
    if (FAILED(m_device.As(&dxgiDev))) { releaseDxgi(); return false; }

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDev->GetAdapter(&adapter))) { releaseDxgi(); return false; }

    // Ищем монитор, на котором находится окно Roblox
    ComPtr<IDXGIOutput> chosenOutput;
    DXGI_OUTPUT_DESC chosenDesc{};
    for (UINT i = 0; ; ++i) {
        ComPtr<IDXGIOutput> out;
        if (adapter->EnumOutputs(i, &out) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_OUTPUT_DESC desc{};
        if (SUCCEEDED(out->GetDesc(&desc))) {
            if (!chosenOutput) {
                chosenOutput = out;
                chosenDesc = desc;
            }
            if (PtInRect(&desc.DesktopCoordinates, pt)) {
                chosenOutput = out;
                chosenDesc = desc;
                break;
            }
        }
    }
    if (!chosenOutput) { releaseDxgi(); return false; }

    ComPtr<IDXGIOutput1> out1;
    if (FAILED(chosenOutput.As(&out1))) { releaseDxgi(); return false; }

    hr = out1->DuplicateOutput(m_device.Get(), &m_dupl);
    if (FAILED(hr) || !m_dupl) { releaseDxgi(); return false; }

    m_outputRect = chosenDesc.DesktopCoordinates;
    m_desktopW = m_outputRect.right - m_outputRect.left;
    m_desktopH = m_outputRect.bottom - m_outputRect.top;
    if (m_desktopW <= 0 || m_desktopH <= 0) { releaseDxgi(); return false; }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)m_desktopW;
    td.Height = (UINT)m_desktopH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = 0;
    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_lastDesktop))) {
        releaseDxgi();
        return false;
    }

    m_dxgiReady = true;
    m_hasFrame = false;
    return true;
}

bool DxgiScreenCapture::ensureStaging(int w, int h) {
    if (w <= 0 || h <= 0) return false;
    if (m_staging && m_stagingW >= w && m_stagingH >= h && m_stagingW <= w * 2 + 64 && m_stagingH <= h * 2 + 64) {
        return true;
    }
    m_staging.Reset();
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = (UINT)w;
    sd.Height = (UINT)h;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(m_device->CreateTexture2D(&sd, nullptr, &m_staging))) {
        m_stagingW = m_stagingH = 0;
        return false;
    }
    m_stagingW = w;
    m_stagingH = h;
    return true;
}

bool DxgiScreenCapture::captureRegion(const RECT& screenRect, std::vector<uint8_t>& outBgra, int& outW, int& outH) {
    std::lock_guard<std::mutex> lock(m_mutex);
    outW = outH = 0;

    POINT center{
        (screenRect.left + screenRect.right) / 2,
        (screenRect.top + screenRect.bottom) / 2
    };

    if (!m_dxgiReady || !PtInRect(&m_outputRect, center)) {
        if (m_initCooldown > 0) {
            --m_initCooldown;
            return false;
        }
        if (!initForPoint(center)) {
            m_initCooldown = 30;
            return false;
        }
    }

    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    ComPtr<IDXGIResource> desktopRes;
    HRESULT hr = m_dupl->AcquireNextFrame(0, &frameInfo, &desktopRes);
    if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) {
        releaseDxgi();
        return false;
    }
    if (SUCCEEDED(hr) && desktopRes) {
        ComPtr<ID3D11Texture2D> frameTex;
        if (SUCCEEDED(desktopRes.As(&frameTex)) && frameTex) {
            m_ctx->CopyResource(m_lastDesktop.Get(), frameTex.Get());
            m_hasFrame = true;
        }
        m_dupl->ReleaseFrame();
    } else if (hr != DXGI_ERROR_WAIT_TIMEOUT) {
        return false;
    }

    if (!m_hasFrame) return false;

    int x0 = std::clamp((int)(screenRect.left - m_outputRect.left), 0, m_desktopW - 1);
    int y0 = std::clamp((int)(screenRect.top  - m_outputRect.top),  0, m_desktopH - 1);
    int x1 = std::clamp((int)(screenRect.right - m_outputRect.left), x0 + 1, m_desktopW);
    int y1 = std::clamp((int)(screenRect.bottom - m_outputRect.top), y0 + 1, m_desktopH);
    int w = x1 - x0;
    int h = y1 - y0;
    if (w < 8 || h < 8) return false;

    if (!ensureStaging(w, h)) return false;

    D3D11_BOX srcBox{};
    srcBox.left = (UINT)x0;
    srcBox.top = (UINT)y0;
    srcBox.right = (UINT)x1;
    srcBox.bottom = (UINT)y1;
    srcBox.front = 0;
    srcBox.back = 1;

    m_ctx->CopySubresourceRegion(m_staging.Get(), 0, 0, 0, 0, m_lastDesktop.Get(), 0, &srcBox);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_ctx->Map(m_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }

    outBgra.resize((size_t)w * (size_t)h * 4);
    const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
    const size_t rowBytes = (size_t)w * 4;
    for (int y = 0; y < h; ++y) {
        std::memcpy(outBgra.data() + (size_t)y * rowBytes, src + (size_t)y * mapped.RowPitch, rowBytes);
    }
    m_ctx->Unmap(m_staging.Get(), 0);

    outW = w;
    outH = h;
    return true;
}

#include "BubbleRenderer.hpp"
#include <algorithm>
#include <unordered_map>
#include <ctime>
#include <cstdio>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

using Microsoft::WRL::ComPtr;

BubbleRenderer::~BubbleRenderer() {
    m_d2dTarget.Reset();
    m_d2dContext.Reset();
    m_d2dDevice.Reset();
    m_d2dFactory.Reset();
    m_dcompVisual.Reset();
    m_dcompTarget.Reset();
    m_dcompDevice.Reset();
    m_swapChain.Reset();
    m_d3dContext.Reset();
    m_d3dDevice.Reset();
}

std::wstring BubbleRenderer::utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(len, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], len);
    return w;
}

std::string BubbleRenderer::hitTest(float x, float y) const {
    std::lock_guard<std::mutex> lock(m_btnMutex);
    for (auto it = m_buttons.rbegin(); it != m_buttons.rend(); ++it) {
        const auto& r = it->rect;
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
            return it->id;
        }
    }
    return "";
}

std::string BubbleRenderer::hitTestDragPanel(float x, float y) const {
    std::lock_guard<std::mutex> lock(m_btnMutex);
    for (auto it = m_dragPanels.rbegin(); it != m_dragPanels.rend(); ++it) {
        const auto& r = it->rect;
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
            return it->id;
        }
    }
    return "";
}

bool BubbleRenderer::isPointInInteractivePanel(float x, float y) const {
    std::lock_guard<std::mutex> lock(m_btnMutex);
    for (const auto& b : m_buttons) {
        const auto& r = b.rect;
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return true;
    }
    for (const auto& p : m_dragPanels) {
        const auto& r = p.rect;
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return true;
    }
    return false;
}

static constexpr float kChatWidth = 415.0f;
static constexpr float kInputPadX = 10.0f;
static constexpr float kInputPadY = 7.0f;
static constexpr float kInputMinH = 34.0f;
static constexpr float kInputMaxH = 148.0f;
static constexpr float kInputFontSize = 14.0f;

ComPtr<IDWriteTextLayout> BubbleRenderer::createInputLayout(const std::wstring& text, float uiScale, float overrideMaxW) const {
    if (!m_dwFactory || !m_fmtChat) return nullptr;
    float s = std::max(0.5f, uiScale);
    float maxW = overrideMaxW;
    if (maxW <= 1.0f) {
        std::lock_guard<std::mutex> lock(m_btnMutex);
        maxW = (m_lastInputMaxWidth > 40.0f) ? m_lastInputMaxWidth : ((kChatWidth - 28.0f - kInputPadX) * s);
    }
    maxW = std::max(40.0f, maxW);
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(m_dwFactory->CreateTextLayout(
        text.c_str(), (UINT32)text.size(), m_fmtChat.Get(), maxW, 2000.0f * s, &layout))) {
        return nullptr;
    }
    if (!text.empty()) {
        layout->SetFontSize(kInputFontSize * s, DWRITE_TEXT_RANGE{0, (UINT32)text.size()});
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    return layout;
}

size_t BubbleRenderer::moveCaretVertical(const std::wstring& text, size_t caret, int dir, float uiScale) const {
    if (text.empty() || dir == 0) return 0;
    caret = std::min(caret, text.size());

    auto layout = createInputLayout(text, uiScale);
    if (!layout) return caret;

    UINT32 lineCount = 0;
    layout->GetLineMetrics(nullptr, 0, &lineCount);
    if (lineCount <= 1) {
        return (dir < 0) ? 0 : text.size();
    }

    std::vector<DWRITE_LINE_METRICS> lines(lineCount);
    if (FAILED(layout->GetLineMetrics(lines.data(), lineCount, &lineCount)) || lineCount == 0) {
        return caret;
    }

    float cx = 0.0f, cy = 0.0f;
    DWRITE_HIT_TEST_METRICS hm{};
    if (FAILED(layout->HitTestTextPosition((UINT32)caret, FALSE, &cx, &cy, &hm))) {
        return caret;
    }

    std::vector<float> lineTops(lineCount);
    std::vector<size_t> lineStarts(lineCount);
    float accY = 0.0f;
    size_t accPos = 0;
    for (UINT32 i = 0; i < lineCount; ++i) {
        lineTops[i] = accY;
        lineStarts[i] = accPos;
        accY += lines[i].height;
        accPos += lines[i].length;
    }

    float caretMidY = cy + hm.height * 0.5f;
    int curLine = (int)lineCount - 1;
    for (UINT32 i = 0; i < lineCount; ++i) {
        if (caretMidY < lineTops[i] + lines[i].height) {
            curLine = (int)i;
            break;
        }
    }

    int targetLine = curLine + (dir < 0 ? -1 : 1);
    if (targetLine < 0) return 0;
    if (targetLine >= (int)lineCount) return text.size();

    float targetY = lineTops[targetLine] + lines[targetLine].height * 0.5f;
    BOOL isTrailing = FALSE, isInside = FALSE;
    DWRITE_HIT_TEST_METRICS newHm{};
    if (FAILED(layout->HitTestPoint(cx, targetY, &isTrailing, &isInside, &newHm))) {
        return caret;
    }

    size_t newPos = (size_t)newHm.textPosition + (isTrailing ? (size_t)newHm.length : 0);
    size_t lineStart = lineStarts[targetLine];
    size_t lineEnd = lineStart + lines[targetLine].length;

    // Не даём каретке перепрыгнуть обратно на следующую строку при мягком переносе
    if (targetLine < (int)lineCount - 1) {
        size_t maxOnLine = (lines[targetLine].newlineLength > 0)
            ? (lineEnd - lines[targetLine].newlineLength)
            : (lineEnd > lineStart ? lineEnd - 1 : lineStart);
        if (newPos > maxOnLine) newPos = maxOnLine;
    }
    if (newPos < lineStart) newPos = lineStart;
    return std::min(newPos, text.size());
}

size_t BubbleRenderer::moveCaretLineBoundary(const std::wstring& text, size_t caret, bool toEnd, float uiScale) const {
    if (text.empty()) return 0;
    caret = std::min(caret, text.size());

    auto layout = createInputLayout(text, uiScale);
    if (!layout) return toEnd ? text.size() : 0;

    UINT32 lineCount = 0;
    layout->GetLineMetrics(nullptr, 0, &lineCount);
    if (lineCount <= 1) return toEnd ? text.size() : 0;

    std::vector<DWRITE_LINE_METRICS> lines(lineCount);
    if (FAILED(layout->GetLineMetrics(lines.data(), lineCount, &lineCount)) || lineCount == 0) {
        return toEnd ? text.size() : 0;
    }

    float cx = 0.0f, cy = 0.0f;
    DWRITE_HIT_TEST_METRICS hm{};
    layout->HitTestTextPosition((UINT32)caret, FALSE, &cx, &cy, &hm);

    float accY = 0.0f;
    size_t accPos = 0;
    int curLine = (int)lineCount - 1;
    std::vector<size_t> lineStarts(lineCount);
    for (UINT32 i = 0; i < lineCount; ++i) {
        lineStarts[i] = accPos;
        if (cy + hm.height * 0.5f < accY + lines[i].height && curLine == (int)lineCount - 1) {
            curLine = (int)i;
        }
        accY += lines[i].height;
        accPos += lines[i].length;
    }

    size_t lineStart = lineStarts[curLine];
    if (!toEnd) return lineStart;

    size_t lineEnd = lineStart + lines[curLine].length;
    if (curLine < (int)lineCount - 1) {
        size_t maxOnLine = (lines[curLine].newlineLength > 0)
            ? (lineEnd - lines[curLine].newlineLength)
            : (lineEnd > lineStart ? lineEnd - 1 : lineStart);
        return std::min(maxOnLine, text.size());
    }
    return std::min(lineEnd, text.size());
}

size_t BubbleRenderer::hitTestInputCaret(const std::wstring& text, float screenX, float screenY, float uiScale) const {
    if (text.empty()) return 0;
    D2D1_POINT_2F origin{};
    float scrollY = 0.0f;
    {
        std::lock_guard<std::mutex> lock(m_btnMutex);
        origin = m_lastInputTextOrigin;
        scrollY = m_lastInputScrollY;
    }
    auto layout = createInputLayout(text, uiScale);
    if (!layout) return text.size();

    float localX = std::max(0.0f, screenX - origin.x);
    float localY = std::max(0.0f, screenY - origin.y + scrollY);
    BOOL isTrailing = FALSE, isInside = FALSE;
    DWRITE_HIT_TEST_METRICS hm{};
    if (FAILED(layout->HitTestPoint(localX, localY, &isTrailing, &isInside, &hm))) {
        return text.size();
    }
    size_t pos = (size_t)hm.textPosition + (isTrailing ? (size_t)hm.length : 0);
    return std::min(pos, text.size());
}

D2D1_RECT_F BubbleRenderer::getChatBoxRect() const {
    std::lock_guard<std::mutex> lock(m_btnMutex);
    return m_lastChatRect;
}

bool BubbleRenderer::isPointInRadioPanel(float x, float y) const {
    std::lock_guard<std::mutex> lock(m_btnMutex);
    const auto& r = m_lastRadioRect;
    return (r.right > r.left) && (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom);
}

// Классическая палитра имён игроков Roblox Chat
D2D1_COLOR_F BubbleRenderer::getPlayerNameColor(const std::string& name) {
    static const D2D1_COLOR_F palette[8] = {
        D2D1::ColorF(0.99f, 0.42f, 0.42f, 1.0f), // Bright Red
        D2D1::ColorF(0.38f, 0.72f, 1.00f, 1.0f), // Bright Blue
        D2D1::ColorF(0.36f, 0.88f, 0.52f, 1.0f), // Earth Green
        D2D1::ColorF(0.76f, 0.54f, 0.98f, 1.0f), // Bright Violet
        D2D1::ColorF(1.00f, 0.68f, 0.30f, 1.0f), // Bright Orange
        D2D1::ColorF(1.00f, 0.90f, 0.36f, 1.0f), // Bright Yellow
        D2D1::ColorF(1.00f, 0.58f, 0.82f, 1.0f), // Light Reddish Violet
        D2D1::ColorF(0.88f, 0.84f, 0.74f, 1.0f)  // Brick Yellow
    };
    unsigned int h = 2166136261u;
    for (unsigned char c : name) {
        h ^= c;
        h *= 16777619u;
    }
    return palette[h % 8];
}

bool BubbleRenderer::initialize(HWND hwnd, int width, int height) {
    m_width = std::max(1, width);
    m_height = std::max(1, height);

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
        &m_d3dDevice, nullptr, &m_d3dContext
    );
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            &m_d3dDevice, nullptr, &m_d3dContext
        );
        if (FAILED(hr)) return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(m_d3dDevice.As(&dxgiDevice))) return false;

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter))) return false;

    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) return false;

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = (UINT)m_width;
    scDesc.Height = (UINT)m_height;
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.Stereo = FALSE;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.Scaling = DXGI_SCALING_STRETCH;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    if (FAILED(dxgiFactory->CreateSwapChainForComposition(dxgiDevice.Get(), &scDesc, nullptr, &m_swapChain))) {
        return false;
    }

    if (FAILED(DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&m_dcompDevice)))) return false;
    if (FAILED(m_dcompDevice->CreateTargetForHwnd(hwnd, TRUE, &m_dcompTarget))) return false;
    if (FAILED(m_dcompDevice->CreateVisual(&m_dcompVisual))) return false;
    if (FAILED(m_dcompVisual->SetContent(m_swapChain.Get()))) return false;
    if (FAILED(m_dcompTarget->SetRoot(m_dcompVisual.Get()))) return false;
    if (FAILED(m_dcompDevice->Commit())) return false;

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts, &m_d2dFactory))) return false;
    if (FAILED(m_d2dFactory->CreateDevice(dxgiDevice.Get(), &m_d2dDevice))) return false;
    if (FAILED(m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dContext))) return false;
    m_d2dContext->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(m_dwFactory.GetAddressOf())))) {
        return false;
    }

    m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"ru-ru", &m_fmtChat);
    m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"ru-ru", &m_fmtBubble);
    m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"ru-ru", &m_fmtHeader);
    m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"ru-ru", &m_fmtSmall);

    if (!createTargetBitmap()) return false;
    m_ready = true;
    return true;
}

bool BubbleRenderer::createTargetBitmap() {
    m_d2dTarget.Reset();
    m_d2dContext->SetTarget(nullptr);

    ComPtr<IDXGISurface> surface;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)
    );

    if (FAILED(m_d2dContext->CreateBitmapFromDxgiSurface(surface.Get(), &props, &m_d2dTarget))) return false;
    m_d2dContext->SetTarget(m_d2dTarget.Get());
    if (m_dcompDevice) m_dcompDevice->Commit();
    return true;
}

void BubbleRenderer::resize(int width, int height) {
    if (!m_ready) return;
    int w = std::max(1, width);
    int h = std::max(1, height);
    if (w == m_width && h == m_height) return;
    m_width = w;
    m_height = h;

    m_d2dTarget.Reset();
    m_d2dContext->SetTarget(nullptr);
    if (SUCCEEDED(m_swapChain->ResizeBuffers(2, (UINT)m_width, (UINT)m_height, DXGI_FORMAT_B8G8R8A8_UNORM, 0))) {
        createTargetBitmap();
    }
}

void BubbleRenderer::drawButton(
    const std::string& id,
    const D2D1_RECT_F& rc,
    const std::wstring& label,
    const OverlayHudState& hud,
    bool active,
    D2D1_COLOR_F accent,
    std::vector<UiButtonRect>& outButtons)
{
    outButtons.push_back({id, rc});
    bool hovered = (hud.mouseX >= rc.left && hud.mouseX <= rc.right && hud.mouseY >= rc.top && hud.mouseY <= rc.bottom);
    float& hv = m_hoverAnim[id];
    float targetHv = hovered ? 1.0f : 0.0f;
    float kHv = 1.0f - std::exp(-m_frameDt * 24.0f);
    hv += (targetHv - hv) * kHv;
    if (std::fabs(targetHv - hv) > 0.008f) {
        m_hasActiveAnim = true;
    } else {
        hv = targetHv;
    }

    auto lerpF = [](float a, float b, float t) { return a + (b - a) * t; };
    D2D1_COLOR_F bgCol = active
        ? D2D1::ColorF(
            accent.r * lerpF(0.34f, 0.44f, hv),
            accent.g * lerpF(0.34f, 0.44f, hv),
            accent.b * lerpF(0.34f, 0.44f, hv),
            0.95f)
        : D2D1::ColorF(
            lerpF(0.11f, 0.21f, hv),
            lerpF(0.13f, 0.24f, hv),
            lerpF(0.16f, 0.30f, hv),
            lerpF(0.88f, 0.96f, hv));

    float bMix = active ? 1.0f : hv;
    D2D1_COLOR_F borderCol = D2D1::ColorF(
        lerpF(0.42f, accent.r, bMix),
        lerpF(0.46f, accent.g, bMix),
        lerpF(0.52f, accent.b, bMix),
        lerpF(0.55f, 0.95f, bMix));

    D2D1_COLOR_F textCol = D2D1::ColorF(0.96f, 0.98f, 1.0f, 1.0f);

    ComPtr<ID2D1SolidColorBrush> brBg, brBorder, brText;
    m_d2dContext->CreateSolidColorBrush(bgCol, &brBg);
    m_d2dContext->CreateSolidColorBrush(borderCol, &brBorder);
    m_d2dContext->CreateSolidColorBrush(textCol, &brText);

    D2D1_ROUNDED_RECT rrc = D2D1::RoundedRect(rc, 5.0f * hud.uiScale, 5.0f * hud.uiScale);
    m_d2dContext->FillRoundedRectangle(rrc, brBg.Get());
    m_d2dContext->DrawRoundedRectangle(rrc, brBorder.Get(), active ? 1.4f : 1.0f);

    ComPtr<IDWriteTextLayout> layout;
    float w = std::max(1.0f, rc.right - rc.left);
    float h = std::max(1.0f, rc.bottom - rc.top);
    m_dwFactory->CreateTextLayout(label.c_str(), (UINT32)label.size(), m_fmtSmall.Get(), w, h, &layout);
    if (layout) {
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_d2dContext->DrawTextLayout(D2D1::Point2F(rc.left, rc.top), layout.Get(), brText.Get());
    }
}

// Классический 3D-пузырь Roblox Bubble Chat над головой персонажа
float BubbleRenderer::drawSpatialBubble(
    const RenderBubbleItem& item,
    float stackOffsetY,
    bool isBottomInStack,
    float baseUiScale,
    float baseOpacity)
{
    const auto& b = item.bubble;
    float s = std::clamp(item.scale * b.popScale * baseUiScale, 0.60f, 1.40f);
    float alpha = std::clamp(b.opacity * baseOpacity, 0.0f, 1.0f);
    if (alpha < 0.02f) return 0.0f;

    std::wstring wText = utf8ToWide(b.text);
    if (wText.empty()) return 0.0f;

    float maxTextW = 285.0f * s;
    float padX = 14.0f * s;
    float padY = 9.0f * s;

    ComPtr<IDWriteTextLayout> textLayout;
    m_dwFactory->CreateTextLayout(wText.c_str(), (UINT32)wText.size(), m_fmtBubble.Get(), maxTextW, 240.0f * s, &textLayout);
    if (!textLayout) return 0.0f;
    textLayout->SetFontSize(16.0f * s, DWRITE_TEXT_RANGE{0, (UINT32)wText.size()});
    textLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    textLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);

    DWRITE_TEXT_METRICS tm{};
    textLayout->GetMetrics(&tm);

    float boxW = std::clamp(tm.widthIncludingTrailingWhitespace + padX * 2.0f, 54.0f * s, maxTextW + padX * 2.0f);
    float boxH = tm.height + padY * 2.0f;
    float radius = 10.0f * s;
    float tailW = 12.0f * s;
    float tailH = 9.0f * s;

    float cx = std::clamp(item.anchorX, boxW * 0.5f + 8.0f, (float)m_width - boxW * 0.5f - 8.0f);
    float baseGap = (isBottomInStack ? (tailH + 6.0f * s) : 6.0f * s);
    float bottomY = item.anchorY - baseGap - stackOffsetY + b.yOffset * s;
    float topY = bottomY - boxH;

    D2D1_RECT_F rc = D2D1::RectF(cx - boxW * 0.5f, topY, cx + boxW * 0.5f, bottomY);
    D2D1_ROUNDED_RECT rrc = D2D1::RoundedRect(rc, radius, radius);

    ComPtr<ID2D1SolidColorBrush> brShadow, brBg, brBorder, brText;
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.24f * alpha), &brShadow);
    bool isRadioBubble = (b.mode == "radio");
    m_d2dContext->CreateSolidColorBrush(
        isRadioBubble ? D2D1::ColorF(0.93f, 0.97f, 1.0f, 0.97f * alpha) : D2D1::ColorF(0.96f, 0.97f, 0.98f, 0.95f * alpha),
        &brBg
    );
    m_d2dContext->CreateSolidColorBrush(
        isRadioBubble ? D2D1::ColorF(0.28f, 0.74f, 0.98f, 0.95f * alpha) : D2D1::ColorF(0.68f, 0.72f, 0.77f, 0.92f * alpha),
        &brBorder
    );
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.11f, 0.12f, 0.14f, 0.99f * alpha), &brText);

    // 1. Двухслойная 3D-тень (даёт объём и чётко отделяет пузырь от фона)
    ComPtr<ID2D1SolidColorBrush> brAmbient;
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f * alpha), &brAmbient);
    D2D1_ROUNDED_RECT shAmbient = D2D1::RoundedRect(
        D2D1::RectF(rc.left - 1.5f * s, rc.top + 1.5f * s, rc.right + 1.5f * s, rc.bottom + 5.5f * s),
        radius + 1.5f * s, radius + 1.5f * s
    );
    m_d2dContext->FillRoundedRectangle(shAmbient, brAmbient.Get());
    D2D1_ROUNDED_RECT shRc = D2D1::RoundedRect(
        D2D1::RectF(rc.left + 0.5f * s, rc.top + 2.2f * s, rc.right + 0.5f * s, rc.bottom + 3.2f * s),
        radius, radius
    );
    m_d2dContext->FillRoundedRectangle(shRc, brShadow.Get());

    // 2. Белая скруглённая подложка
    m_d2dContext->FillRoundedRectangle(rrc, brBg.Get());
    m_d2dContext->DrawRoundedRectangle(rrc, brBorder.Get(), 1.35f * s);

    // 3. Хвостик-указатель вниз у нижнего пузыря над головой
    if (isBottomInStack) {
        ComPtr<ID2D1PathGeometry> tailGeo;
        if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&tailGeo))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(tailGeo->Open(&sink))) {
                float halfTW = tailW * 0.5f;
                sink->BeginFigure(D2D1::Point2F(cx - halfTW, rc.bottom - 1.5f * s), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(cx + halfTW, rc.bottom - 1.5f * s));
                sink->AddLine(D2D1::Point2F(cx, rc.bottom + tailH));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                m_d2dContext->FillGeometry(tailGeo.Get(), brBg.Get());
            }
        }
        float halfTW = tailW * 0.5f;
        m_d2dContext->DrawLine(D2D1::Point2F(cx - halfTW, rc.bottom), D2D1::Point2F(cx, rc.bottom + tailH), brBorder.Get(), 1.35f * s);
        m_d2dContext->DrawLine(D2D1::Point2F(cx + halfTW, rc.bottom), D2D1::Point2F(cx, rc.bottom + tailH), brBorder.Get(), 1.35f * s);
    }

    // 4. Читаемый текст по центру
    float textLeft = rc.left + (boxW - maxTextW) * 0.5f;
    m_d2dContext->DrawTextLayout(D2D1::Point2F(textLeft, rc.top + padY), textLayout.Get(), brText.Get());

    return boxH + 6.0f * s;
}

static std::wstring formatTimestampHMS(long long unixSec) {
    if (unixSec <= 0) return L"[--:--:--] ";
    time_t t = (time_t)unixSec;
    struct tm tmBuf{};
    if (localtime_s(&tmBuf, &t) != 0) return L"[--:--:--] ";
    wchar_t buf[32];
    swprintf_s(buf, L"[%02d:%02d:%02d] ", tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
    return buf;
}

// Чистая строка ввода без поля истории сообщений (перетаскивается за ручку ⋮⋮, авторасширяется вверх)
D2D1_RECT_F BubbleRenderer::drawInputBar(
    const OverlayHudState& hud,
    std::vector<UiButtonRect>& outButtons)
{
    if (!hud.showChatBox) return D2D1::RectF(0, 0, 0, 0);

    float s = hud.uiScale;
    bool canRadio = hud.hasRadio || hud.forceRadioOverlay;
    bool radioActive = canRadio && hud.radioInputMode;

    float w = (canRadio ? (kChatWidth + 56.0f) : kChatWidth) * s;
    float gripW = 24.0f * s;
    float modePillW = canRadio ? (62.0f * s) : 0.0f;
    float textLeftOff = gripW + (canRadio ? (modePillW + 8.0f * s) : (4.0f * s));
    float maxTextW = std::max(40.0f, w - textLeftOff - kInputPadX * s);

    ComPtr<IDWriteTextLayout> inputLayout;
    float targetBarH = kInputMinH * s;
    if (hud.inputOpen && !hud.inputText.empty()) {
        inputLayout = createInputLayout(hud.inputText, s, maxTextW);
        if (inputLayout) {
            DWRITE_TEXT_METRICS itm{};
            inputLayout->GetMetrics(&itm);
            targetBarH = std::clamp(itm.height + kInputPadY * 2.0f * s, kInputMinH * s, kInputMaxH * s);
        }
    }
    if (m_inputBarHAnim <= 1.0f) {
        m_inputBarHAnim = targetBarH;
    } else {
        float kBar = 1.0f - std::exp(-m_frameDt * 28.0f);
        m_inputBarHAnim += (targetBarH - m_inputBarHAnim) * kBar;
        if (std::fabs(targetBarH - m_inputBarHAnim) > 0.35f) {
            m_hasActiveAnim = true;
        } else {
            m_inputBarHAnim = targetBarH;
        }
    }
    float barH = m_inputBarHAnim;

    float targetFocus = hud.inputOpen ? 1.0f : 0.0f;
    m_inputFocusAnim += (targetFocus - m_inputFocusAnim) * (1.0f - std::exp(-m_frameDt * 22.0f));
    if (std::fabs(targetFocus - m_inputFocusAnim) > 0.008f) {
        m_hasActiveAnim = true;
    } else {
        m_inputFocusAnim = targetFocus;
    }

    float baseBottom = (float)m_height - 26.0f * s + hud.chatOffsetY;
    float x = std::clamp(16.0f * s + hud.chatOffsetX, 4.0f, std::max(4.0f, (float)m_width - w - 4.0f));
    float y = std::clamp(baseBottom - barH, 4.0f, std::max(4.0f, (float)m_height - barH - 4.0f));

    D2D1_RECT_F barRc = D2D1::RectF(x, y, x + w, y + barH);

    D2D1_RECT_F gripRc = D2D1::RectF(barRc.left, barRc.top, barRc.left + gripW, barRc.bottom);
    D2D1_RECT_F textHitRc = D2D1::RectF(barRc.left + textLeftOff - 2.0f * s, barRc.top, barRc.right, barRc.bottom);

    if (!hud.bioModalOpen) {
        outButtons.push_back({"focus_chat_input", textHitRc});
    }

    bool barHovered = (hud.mouseX >= barRc.left && hud.mouseX <= barRc.right &&
                       hud.mouseY >= barRc.top && hud.mouseY <= barRc.bottom);
    float visAlpha = (hud.inputOpen || barHovered || hud.draggingPanel == "chat")
        ? 1.0f
        : std::clamp(hud.chatActivityAlpha, 0.35f, 1.0f);

    float idleAlpha = barHovered ? 0.74f : (0.50f * visAlpha);
    float barAlpha = idleAlpha + (0.90f - idleAlpha) * m_inputFocusAnim;

    D2D1_COLOR_F radioAccent = D2D1::ColorF(0.32f, 0.82f, 1.0f, 1.0f);
    D2D1_COLOR_F borderCol = radioActive
        ? D2D1::ColorF(0.32f, 0.82f, 1.0f, hud.inputOpen ? 0.90f : 0.65f * visAlpha)
        : (hud.inputOpen ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.75f)
                         : (barHovered ? D2D1::ColorF(0.36f, 0.74f, 1.0f, 0.80f)
                                       : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f * visAlpha)));

    ComPtr<ID2D1SolidColorBrush> brBarBg, brBarBorder, brText, brHint, brCaret, brGrip;
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.05f, 0.06f, 0.08f, barAlpha), &brBarBg);
    m_d2dContext->CreateSolidColorBrush(borderCol, &brBarBorder);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.97f, 0.98f, 1.0f, 0.98f), &brText);
    m_d2dContext->CreateSolidColorBrush(
        radioActive ? D2D1::ColorF(0.68f, 0.90f, 1.0f, 0.90f * visAlpha) : D2D1::ColorF(0.84f, 0.87f, 0.92f, 0.84f * visAlpha),
        &brHint
    );
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f), &brCaret);
    m_d2dContext->CreateSolidColorBrush(
        (hud.draggingPanel == "chat" || (hud.mouseX >= gripRc.left && hud.mouseX <= gripRc.right && hud.mouseY >= gripRc.top && hud.mouseY <= gripRc.bottom))
            ? D2D1::ColorF(0.36f, 0.74f, 1.0f, 0.95f)
            : D2D1::ColorF(0.75f, 0.80f, 0.86f, 0.60f * visAlpha),
        &brGrip
    );

    m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(barRc, 6.0f * s, 6.0f * s), brBarBg.Get());
    m_d2dContext->DrawRoundedRectangle(D2D1::RoundedRect(barRc, 6.0f * s, 6.0f * s), brBarBorder.Get(), 1.15f * s);

    // 6 точек (ручка перетаскивания слева)
    float gx0 = gripRc.left + 8.0f * s;
    float gx1 = gripRc.left + 14.0f * s;
    float gMidY = (gripRc.top + gripRc.bottom) * 0.5f;
    for (int row = -1; row <= 1; ++row) {
        float gy = gMidY + row * 5.0f * s;
        m_d2dContext->FillEllipse(D2D1::Ellipse(D2D1::Point2F(gx0, gy), 1.3f * s, 1.3f * s), brGrip.Get());
        m_d2dContext->FillEllipse(D2D1::Ellipse(D2D1::Point2F(gx1, gy), 1.3f * s, 1.3f * s), brGrip.Get());
    }

    // Кнопка переключения ЧАТ / РАЦИЯ прямо в строке ввода (видна, только когда у игрока есть рация)
    if (canRadio) {
        float btnH = 22.0f * s;
        float btnY = barRc.top + (barH - btnH) * 0.5f;
        D2D1_RECT_F modeRc = D2D1::RectF(barRc.left + gripW + 2.0f * s, btnY, barRc.left + gripW + 2.0f * s + modePillW, btnY + btnH);
        std::vector<UiButtonRect> dummyButtons;
        auto& targetBtns = (!hud.bioModalOpen) ? outButtons : dummyButtons;
        drawButton(
            "toggle_radio_input",
            modeRc,
            radioActive ? L"РАЦИЯ" : L"ЧАТ",
            hud,
            radioActive,
            radioActive ? radioAccent : D2D1::ColorF(0.62f, 0.68f, 0.78f, 1.0f),
            targetBtns
        );
    }

    D2D1_RECT_F innerRc = D2D1::RectF(
        barRc.left + textLeftOff,
        barRc.top + kInputPadY * s,
        barRc.right - kInputPadX * s,
        barRc.bottom - kInputPadY * s
    );

    float scrollY = 0.0f;
    if (hud.inputOpen) {
        if (!inputLayout) inputLayout = createInputLayout(hud.inputText, s, maxTextW);

        m_d2dContext->PushAxisAlignedClip(innerRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        if (inputLayout) {
            size_t caretPos = std::min(hud.inputCaret, hud.inputText.size());
            float cx = 0.0f, cy = 0.0f;
            DWRITE_HIT_TEST_METRICS hm{};
            inputLayout->HitTestTextPosition((UINT32)caretPos, FALSE, &cx, &cy, &hm);

            float caretH = (hm.height > 2.0f) ? hm.height : (18.0f * s);
            float visibleH = std::max(1.0f, innerRc.bottom - innerRc.top);

            if (cy + caretH > visibleH) {
                scrollY = (cy + caretH) - visibleH;
            }

            D2D1_POINT_2F drawOrigin = D2D1::Point2F(innerRc.left, innerRc.top - scrollY);
            if (!hud.inputText.empty()) {
                m_d2dContext->DrawTextLayout(drawOrigin, inputLayout.Get(), brText.Get());
            }

            if (hud.caretVisible) {
                float drawCx = std::clamp(innerRc.left + cx, innerRc.left, innerRc.right - 1.0f);
                float drawCy = innerRc.top + cy - scrollY;
                m_d2dContext->DrawLine(
                    D2D1::Point2F(drawCx, drawCy + 1.0f * s),
                    D2D1::Point2F(drawCx, drawCy + caretH - 1.0f * s),
                    brCaret.Get(),
                    1.5f * s
                );
            }
        }

        m_d2dContext->PopAxisAlignedClip();
    } else {
        std::wstring placeholder = radioActive
            ? L"Пишешь в рацию... (Tab — обычный чат)"
            : (canRadio ? L"Нажми / чтобы написать (Tab — рация)"
                        : L"Нажми / чтобы написать...");
        m_d2dContext->DrawText(placeholder.c_str(), (UINT32)placeholder.size(), m_fmtSmall.Get(), innerRc, brHint.Get());
    }

    {
        std::lock_guard<std::mutex> lock(m_btnMutex);
        m_lastInputTextOrigin = D2D1::Point2F(innerRc.left, innerRc.top);
        m_lastInputScrollY = scrollY;
        m_lastInputMaxWidth = maxTextW;
    }

    return barRc;
}

// Оверлей рации COMMUNICATIONS RADIO — появляется выше стандартной рации SCP:RP, когда у игрока есть Radio
D2D1_RECT_F BubbleRenderer::drawRadioOverlay(
    const std::vector<AnimatedBubble>& radioHistory,
    const OverlayHudState& hud,
    std::vector<UiButtonRect>& outButtons,
    D2D1_RECT_F& outFullRect)
{
    outFullRect = D2D1::RectF(0, 0, 0, 0);
    if (!(hud.hasRadio || hud.forceRadioOverlay)) {
        return D2D1::RectF(0, 0, 0, 0);
    }

    float s = hud.uiScale;
    float w = 445.0f * s;
    float hdrH = 28.0f * s;
    float bodyH = hud.radioCollapsed ? 0.0f : (152.0f * s);
    float totalH = hdrH + bodyH;

    // Стандартная позиция: правый нижний край, прямо над стандартным окном COMMUNICATIONS RADIO в SCP:RP
    float defaultX = (float)m_width - w - 18.0f * s;
    float defaultY = (float)m_height - (hdrH + 152.0f * s) - 215.0f * s;
    float x = std::clamp(defaultX + hud.radioOffsetX, 4.0f, std::max(4.0f, (float)m_width - w - 4.0f));
    float y = std::clamp(defaultY + hud.radioOffsetY, 4.0f, std::max(4.0f, (float)m_height - totalH - 4.0f));

    D2D1_RECT_F fullRc = D2D1::RectF(x, y, x + w, y + totalH);
    D2D1_RECT_F hdrRc  = D2D1::RectF(x, y, x + w, y + hdrH);
    D2D1_RECT_F bodyRc = D2D1::RectF(x, y + hdrH, x + w, y + totalH);
    outFullRect = fullRc;

    bool hdrHovered = (hud.mouseX >= hdrRc.left && hud.mouseX <= hdrRc.right &&
                       hud.mouseY >= hdrRc.top && hud.mouseY <= hdrRc.bottom);
    bool draggingThis = (hud.draggingPanel == "radio");

    ComPtr<ID2D1SolidColorBrush> brBodyBg, brHdrBg, brBorder, brTitle, brText, brMuted, brShadow, brGrip, brDot;
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.11f, 0.12f, 0.14f, 0.68f), &brBodyBg);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.08f, 0.09f, 0.10f, 0.92f), &brHdrBg);
    m_d2dContext->CreateSolidColorBrush(
        (draggingThis || hdrHovered || hud.holdingRadio)
            ? D2D1::ColorF(0.32f, 0.82f, 1.0f, 0.55f)
            : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.55f),
        &brBorder
    );
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.97f, 0.98f, 1.0f, 0.98f), &brTitle);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.97f, 1.0f, 0.96f), &brText);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.68f, 0.73f, 0.80f, 0.86f), &brMuted);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.72f), &brShadow);
    m_d2dContext->CreateSolidColorBrush(
        (draggingThis || hdrHovered)
            ? D2D1::ColorF(0.32f, 0.82f, 1.0f, 0.95f)
            : D2D1::ColorF(0.75f, 0.80f, 0.86f, 0.55f),
        &brGrip
    );
    m_d2dContext->CreateSolidColorBrush(
        hud.holdingRadio ? D2D1::ColorF(0.28f, 0.92f, 0.58f, 0.98f) : D2D1::ColorF(0.32f, 0.82f, 1.0f, 0.80f),
        &brDot
    );

    // Подложка всего окна в стиле COMMUNICATIONS RADIO из SCP:RP
    float rad = 6.0f * s;
    if (!hud.radioCollapsed) {
        m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(fullRc, rad, rad), brBodyBg.Get());
    }
    m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(hdrRc, rad, rad), brHdrBg.Get());
    if (!hud.radioCollapsed) {
        // Выравниваем нижние углы шапки, чтобы переход в тело был прямым как на скриншоте SCP:RP
        m_d2dContext->FillRectangle(D2D1::RectF(hdrRc.left, hdrRc.bottom - rad, hdrRc.right, hdrRc.bottom), brHdrBg.Get());
    }
    m_d2dContext->DrawRoundedRectangle(D2D1::RoundedRect(fullRc, rad, rad), brBorder.Get(), 1.0f);

    // Кнопка сворачивания слева ('v' / '>') — точь-в-точь как в SCP:RP
    D2D1_RECT_F collapseRc = D2D1::RectF(hdrRc.left + 4.0f * s, hdrRc.top + 3.0f * s, hdrRc.left + 28.0f * s, hdrRc.bottom - 3.0f * s);
    if (!hud.bioModalOpen) {
        outButtons.push_back({"toggle_radio_collapse", collapseRc});
    }
    std::wstring arrowTxt = hud.radioCollapsed ? L">" : L"v";
    ComPtr<IDWriteTextLayout> arrowLayout;
    m_dwFactory->CreateTextLayout(arrowTxt.c_str(), (UINT32)arrowTxt.size(), m_fmtHeader.Get(), 24.0f * s, hdrH - 6.0f * s, &arrowLayout);
    if (arrowLayout) {
        arrowLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        arrowLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_d2dContext->DrawTextLayout(D2D1::Point2F(collapseRc.left, collapseRc.top), arrowLayout.Get(), brTitle.Get());
    }

    // Заголовок по центру: COMMUNICATIONS RADIO
    std::wstring titleTxt = hud.holdingRadio ? L"COMMUNICATIONS RADIO  ● TX" : L"COMMUNICATIONS RADIO";
    ComPtr<IDWriteTextLayout> titleLayout;
    m_dwFactory->CreateTextLayout(titleTxt.c_str(), (UINT32)titleTxt.size(), m_fmtHeader.Get(), w - 64.0f * s, hdrH, &titleLayout);
    if (titleLayout) {
        titleLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        titleLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_d2dContext->DrawTextLayout(D2D1::Point2F(hdrRc.left + 32.0f * s, hdrRc.top), titleLayout.Get(), brTitle.Get());
    }

    // 6 точек перетаскивания справа в шапке
    float gx0 = hdrRc.right - 17.0f * s;
    float gx1 = hdrRc.right - 11.0f * s;
    float gMidY = (hdrRc.top + hdrRc.bottom) * 0.5f;
    for (int row = -1; row <= 1; ++row) {
        float gy = gMidY + row * 4.5f * s;
        m_d2dContext->FillEllipse(D2D1::Ellipse(D2D1::Point2F(gx0, gy), 1.2f * s, 1.2f * s), brGrip.Get());
        m_d2dContext->FillEllipse(D2D1::Ellipse(D2D1::Point2F(gx1, gy), 1.2f * s, 1.2f * s), brGrip.Get());
    }

    // Список радиосообщений снизу вверх
    if (!hud.radioCollapsed) {
        D2D1_RECT_F listRc = D2D1::RectF(bodyRc.left + 8.0f * s, bodyRc.top + 5.0f * s, bodyRc.right - 8.0f * s, bodyRc.bottom - 6.0f * s);
        m_d2dContext->PushAxisAlignedClip(listRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        if (radioHistory.empty()) {
            std::wstring hint = hud.holdingRadio
                ? L"Рация в руках — жми / чтобы сказать в эфир"
                : L"В эфире тихо. Возьми рацию или нажми Tab в чате.";
            m_d2dContext->DrawText(hint.c_str(), (UINT32)hint.size(), m_fmtSmall.Get(), listRc, brMuted.Get());
        } else {
            int total = (int)radioHistory.size();
            int maxScroll = std::max(0, total - 1);
            int scroll = std::clamp(hud.radioScrollOffset, 0, maxScroll);
            int endIdx = total - scroll;

            float curBottom = listRc.bottom - 2.0f * s;
            float contentW = (listRc.right - listRc.left) - 8.0f * s;

            for (int i = endIdx - 1; i >= 0 && curBottom > listRc.top + 2.0f * s; --i) {
                const auto& m = radioHistory[i];
                std::wstring wTeam = (!m.senderTeam.empty() && m.senderTeam != "Unknown")
                    ? (L"[" + utf8ToWide(m.senderTeam) + L"] ")
                    : L"[RADIO] ";
                std::wstring wName = utf8ToWide(m.senderName) + L": ";
                std::wstring wFull = wTeam + wName + utf8ToWide(m.text);

                ComPtr<IDWriteTextLayout> layout;
                m_dwFactory->CreateTextLayout(wFull.c_str(), (UINT32)wFull.size(), m_fmtChat.Get(), contentW, 140.0f * s, &layout);
                if (!layout) continue;

                layout->SetFontSize(13.0f * s, DWRITE_TEXT_RANGE{0, (UINT32)wFull.size()});
                layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_RANGE{0, (UINT32)(wTeam.size() + wName.size())});
                layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

                layout->SetDrawingEffect(brDot.Get(), DWRITE_TEXT_RANGE{0, (UINT32)wTeam.size()});
                D2D1_COLOR_F nameCol = getPlayerNameColor(m.senderName);
                ComPtr<ID2D1SolidColorBrush> brName;
                m_d2dContext->CreateSolidColorBrush(nameCol, &brName);
                layout->SetDrawingEffect(brName.Get(), DWRITE_TEXT_RANGE{(UINT32)wTeam.size(), (UINT32)wName.size()});

                DWRITE_TEXT_METRICS tm{};
                layout->GetMetrics(&tm);
                float rowH = tm.height + 3.5f * s;
                float rowTop = curBottom - rowH;

                m_d2dContext->DrawTextLayout(D2D1::Point2F(listRc.left + 5.0f * s, rowTop + 1.0f * s), layout.Get(), brShadow.Get());
                m_d2dContext->DrawTextLayout(D2D1::Point2F(listRc.left + 4.0f * s, rowTop), layout.Get(), brText.Get());

                curBottom = rowTop;
            }
        }

        m_d2dContext->PopAxisAlignedClip();
    }

    // Возвращаем шапку для перетаскивания (в обычной игре тело клик-сквозь, а при открытом чате всё окно скроллится!)
    return hud.inputOpen ? fullRc : hdrRc;
}

// Окно логов чата — доступно ТОЛЬКО модераторам и владельцу (кнопка ЛОГИ или F6)
D2D1_RECT_F BubbleRenderer::drawModLogsModal(
    const std::vector<AnimatedBubble>& chatHistory,
    const OverlayHudState& hud,
    std::vector<UiButtonRect>& outButtons)
{
    if (!(hud.isModerator || hud.isOwner) || !hud.modLogsOpen) {
        return D2D1::RectF(0, 0, 0, 0);
    }

    float s = hud.uiScale;
    float w = 540.0f * s;
    float h = 350.0f * s;
    float x = std::clamp(16.0f * s + hud.modLogOffsetX, 4.0f, std::max(4.0f, (float)m_width - w - 4.0f));
    float y = std::clamp(90.0f * s + hud.modLogOffsetY, 4.0f, std::max(4.0f, (float)m_height - h - 4.0f));

    D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
    D2D1_RECT_F hdrRc = D2D1::RectF(x, y, x + w, y + 36.0f * s);
    D2D1_RECT_F listRc = D2D1::RectF(x + 8.0f * s, y + 40.0f * s, x + w - 8.0f * s, y + h - 28.0f * s);

    D2D1_COLOR_F amber = D2D1::ColorF(0.98f, 0.72f, 0.24f, 1.0f);
    D2D1_COLOR_F blue  = D2D1::ColorF(0.36f, 0.74f, 1.0f, 1.0f);
    D2D1_COLOR_F red   = D2D1::ColorF(0.92f, 0.34f, 0.34f, 1.0f);

    ComPtr<ID2D1SolidColorBrush> brBg, brHdrBg, brBorder, brTitle, brText, brMuted, brShadow, brLine;
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.06f, 0.07f, 0.10f, 0.92f), &brBg);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.10f, 0.12f, 0.16f, 0.96f), &brHdrBg);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.98f, 0.72f, 0.24f, 0.45f), &brBorder);
    m_d2dContext->CreateSolidColorBrush(amber, &brTitle);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.98f, 1.0f, 0.96f), &brText);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.65f, 0.70f, 0.78f, 0.85f), &brMuted);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.65f), &brShadow);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f), &brLine);

    m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.0f * s, 8.0f * s), brBg.Get());
    m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(hdrRc, 8.0f * s, 8.0f * s), brHdrBg.Get());
    m_d2dContext->DrawRoundedRectangle(D2D1::RoundedRect(rc, 8.0f * s, 8.0f * s), brBorder.Get(), 1.2f * s);
    m_d2dContext->DrawLine(D2D1::Point2F(x + 2.0f, y + 36.0f * s), D2D1::Point2F(x + w - 2.0f, y + 36.0f * s), brLine.Get(), 1.0f);

    std::wstring title = L"Логи чата  (" + std::to_wstring(chatHistory.size()) + L")";
    m_d2dContext->DrawText(title.c_str(), (UINT32)title.size(), m_fmtHeader.Get(),
        D2D1::RectF(x + 12.0f * s, y + 8.0f * s, x + w - 210.0f * s, y + 30.0f * s), brTitle.Get());

    std::vector<UiButtonRect> dummyButtons;
    auto& targetBtns = (!hud.bioModalOpen) ? outButtons : dummyButtons;

    drawButton("refresh_mod_logs", D2D1::RectF(x + w - 204.0f * s, y + 6.0f * s, x + w - 124.0f * s, y + 30.0f * s), L"Обновить", hud, false, blue, targetBtns);
    drawButton("copy_mod_logs",    D2D1::RectF(x + w - 118.0f * s, y + 6.0f * s, x + w - 38.0f * s,  y + 30.0f * s), L"Скопировать", hud, false, amber, targetBtns);
    drawButton("close_mod_logs",   D2D1::RectF(x + w - 32.0f * s,  y + 6.0f * s, x + w - 8.0f * s,   y + 30.0f * s), L"X", hud, false, red, targetBtns);

    // Отрисовка логов снизу вверх с прокруткой колесом мыши
    m_d2dContext->PushAxisAlignedClip(listRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (chatHistory.empty()) {
        std::wstring emptyMsg = L"Пока пусто. Нажми «Обновить», чтобы подгрузить последние 30 минут.";
        m_d2dContext->DrawText(emptyMsg.c_str(), (UINT32)emptyMsg.size(), m_fmtSmall.Get(),
            D2D1::RectF(listRc.left + 8.0f * s, listRc.top + 12.0f * s, listRc.right - 8.0f * s, listRc.bottom), brMuted.Get());
    } else {
        int total = (int)chatHistory.size();
        int maxScroll = std::max(0, total - 1);
        int scroll = std::clamp(hud.modLogScrollOffset, 0, maxScroll);
        int endIdx = total - scroll;

        float curBottom = listRc.bottom - 4.0f * s;
        float contentW = (listRc.right - listRc.left) - 12.0f * s;

        for (int i = endIdx - 1; i >= 0 && curBottom > listRc.top + 2.0f * s; --i) {
            const auto& m = chatHistory[i];
            std::wstring wTime = formatTimestampHMS(m.serverTime);
            std::wstring wName = (m.mode == "radio" ? L"[RADIO] " : L"") + utf8ToWide(m.senderName) + L": ";
            std::wstring wFull = wTime + wName + utf8ToWide(m.text);

            ComPtr<IDWriteTextLayout> layout;
            m_dwFactory->CreateTextLayout(wFull.c_str(), (UINT32)wFull.size(), m_fmtChat.Get(), contentW, 200.0f * s, &layout);
            if (!layout) continue;

            layout->SetFontSize(13.0f * s, DWRITE_TEXT_RANGE{0, (UINT32)wFull.size()});
            layout->SetFontWeight(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_RANGE{0, (UINT32)wTime.size()});
            layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_RANGE{(UINT32)wTime.size(), (UINT32)wName.size()});
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

            layout->SetDrawingEffect(brMuted.Get(), DWRITE_TEXT_RANGE{0, (UINT32)wTime.size()});
            D2D1_COLOR_F nameCol = getPlayerNameColor(m.senderName);
            ComPtr<ID2D1SolidColorBrush> brName;
            m_d2dContext->CreateSolidColorBrush(nameCol, &brName);
            layout->SetDrawingEffect(brName.Get(), DWRITE_TEXT_RANGE{(UINT32)wTime.size(), (UINT32)wName.size()});

            DWRITE_TEXT_METRICS tm{};
            layout->GetMetrics(&tm);
            float rowH = tm.height + 4.0f * s;
            float rowTop = curBottom - rowH;

            m_d2dContext->DrawTextLayout(D2D1::Point2F(listRc.left + 7.0f * s, rowTop + 1.0f * s), layout.Get(), brShadow.Get());
            m_d2dContext->DrawTextLayout(D2D1::Point2F(listRc.left + 6.0f * s, rowTop), layout.Get(), brText.Get());

            curBottom = rowTop;
        }
    }

    m_d2dContext->PopAxisAlignedClip();

    // Нижняя подсказка
    m_d2dContext->DrawLine(D2D1::Point2F(x + 8.0f * s, y + h - 25.0f * s), D2D1::Point2F(x + w - 8.0f * s, y + h - 25.0f * s), brLine.Get(), 1.0f);
    std::wstring footer = hud.isOwner
        ? L"Колесо — прокрутка  •  В чате: mod <ник> / unmod <ник>"
        : L"Колесо — прокрутка  •  F6 — открыть/скрыть";
    m_d2dContext->DrawText(footer.c_str(), (UINT32)footer.size(), m_fmtSmall.Get(),
        D2D1::RectF(x + 12.0f * s, y + h - 21.0f * s, x + w - 12.0f * s, y + h - 3.0f * s), brMuted.Get());

    return rc;
}

// Компактное уведомление под верхней плашкой (результат mod/unmod, копирования логов и т.д.)
void BubbleRenderer::drawToast(const OverlayHudState& hud) {
    float targetSlide = (!hud.toastMsg.empty() && hud.toastAlpha >= 0.02f) ? 1.0f : 0.0f;
    m_toastSlideAnim += (targetSlide - m_toastSlideAnim) * (1.0f - std::exp(-m_frameDt * 22.0f));
    if (std::fabs(targetSlide - m_toastSlideAnim) > 0.008f) m_hasActiveAnim = true;
    else m_toastSlideAnim = targetSlide;

    if (hud.toastMsg.empty() || hud.toastAlpha < 0.02f) return;
    float s = hud.uiScale;
    std::wstring wMsg = utf8ToWide(hud.toastMsg);
    float w = std::clamp((float)wMsg.size() * 7.6f * s + 28.0f * s, 210.0f * s, 520.0f * s);
    float h = 26.0f * s;
    float x = ((float)m_width - w) * 0.5f + hud.pillOffsetX;
    float slideOff = (1.0f - m_toastSlideAnim) * (-8.0f * s);
    float y = 42.0f * s + hud.pillOffsetY + slideOff;
    x = std::clamp(x, 4.0f, std::max(4.0f, (float)m_width - w - 4.0f));
    y = std::clamp(y, 4.0f, std::max(4.0f, (float)m_height - h - 4.0f));

    D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
    float a = std::clamp(hud.toastAlpha, 0.0f, 1.0f);

    ComPtr<ID2D1SolidColorBrush> brBg, brBorder, brTxt;
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.08f, 0.10f, 0.14f, 0.90f * a), &brBg);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.98f, 0.72f, 0.24f, 0.80f * a), &brBorder);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.98f * a), &brTxt);

    m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f * s, 6.0f * s), brBg.Get());
    m_d2dContext->DrawRoundedRectangle(D2D1::RoundedRect(rc, 6.0f * s, 6.0f * s), brBorder.Get(), 1.0f);

    ComPtr<IDWriteTextLayout> layout;
    m_dwFactory->CreateTextLayout(wMsg.c_str(), (UINT32)wMsg.size(), m_fmtSmall.Get(), w - 12.0f * s, h, &layout);
    if (layout) {
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_d2dContext->DrawTextLayout(D2D1::Point2F(x + 6.0f * s, y), layout.Get(), brTxt.Get());
    }
}

// Компактная плашка статуса вверху (перетаскиваемая)
D2D1_RECT_F BubbleRenderer::drawTopPill(const OverlayHudState& hud, std::vector<UiButtonRect>& outButtons) {
    float s = hud.uiScale;
    bool canMod = (hud.isModerator || hud.isOwner);
    std::wstring statusTxt = hud.serverOnline
        ? L"● ONLINE"
        : (hud.lastHttpStatus != 0
            ? (L"● OFF (" + std::to_wstring(hud.lastHttpStatus) + L")")
            : (hud.lastWinError != 0 ? (L"● ERR " + std::to_wstring(hud.lastWinError)) : L"● OFFLINE"));
    std::wstring userTxt = hud.bioVerified
        ? utf8ToWide(hud.verifiedUsername)
        : (L"ID: " + utf8ToWide(hud.userId.empty() ? "—" : hud.userId));
    if (hud.isOwner) userTxt += L" [OWN]";
    else if (hud.isModerator) userTxt += L" [MOD]";

    std::wstring label = L"SCP 3D   " + statusTxt + L"  |  " + userTxt;

    float modeBtnW = 76.0f * s;
    float modBtnW  = canMod ? 76.0f * s : 0.0f;
    float bioBtnW  = 64.0f * s;
    float gap = 5.0f * s;
    float rightBlockW = bioBtnW + modeBtnW + modBtnW + (canMod ? gap * 3.0f : gap * 2.0f) + 8.0f * s;

    float w = 325.0f * s + rightBlockW;
    float h = 25.0f * s;
    float x = std::clamp(((float)m_width - w) * 0.5f + hud.pillOffsetX, 4.0f, std::max(4.0f, (float)m_width - w - 4.0f));
    float y = std::clamp(4.0f * s + hud.pillOffsetY, 2.0f, std::max(2.0f, (float)m_height - h - 4.0f));
    D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);

    ComPtr<ID2D1SolidColorBrush> brBg, brBorder, brStatus;
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.06f, 0.07f, 0.09f, 0.62f), &brBg);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f), &brBorder);
    m_d2dContext->CreateSolidColorBrush(
        hud.serverOnline ? D2D1::ColorF(0.32f, 0.90f, 0.58f, 0.95f) : D2D1::ColorF(0.95f, 0.40f, 0.36f, 0.95f),
        &brStatus
    );

    m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(rc, 14.0f * s, 14.0f * s), brBg.Get());
    m_d2dContext->DrawRoundedRectangle(D2D1::RoundedRect(rc, 14.0f * s, 14.0f * s), brBorder.Get(), 1.0f);

    D2D1_RECT_F txtRc = D2D1::RectF(rc.left + 12.0f * s, rc.top + 5.0f * s, rc.right - rightBlockW - 4.0f * s, rc.bottom - 3.0f * s);
    m_d2dContext->DrawText(label.c_str(), (UINT32)label.size(), m_fmtSmall.Get(), txtRc, brStatus.Get());

    std::vector<UiButtonRect> dummyButtons;
    auto& targetBtns = (!hud.bioModalOpen) ? outButtons : dummyButtons;

    float curRight = rc.right - 6.0f * s;
    drawButton(
        "open_bio",
        D2D1::RectF(curRight - bioBtnW, rc.top + 3.0f * s, curRight, rc.bottom - 3.0f * s),
        L"BIO / ID",
        hud,
        !hud.bioVerified,
        D2D1::ColorF(0.36f, 0.74f, 1.0f, 1.0f),
        targetBtns
    );
    curRight -= (bioBtnW + gap);

    drawButton(
        "toggle_3d_mode",
        D2D1::RectF(curRight - modeBtnW, rc.top + 3.0f * s, curRight, rc.bottom - 3.0f * s),
        hud.native3dMode ? L"3D: ИГРА" : L"3D: 60FPS",
        hud,
        hud.native3dMode,
        hud.native3dMode ? D2D1::ColorF(0.28f, 0.88f, 0.56f, 1.0f) : D2D1::ColorF(0.62f, 0.68f, 0.78f, 1.0f),
        targetBtns
    );
    curRight -= (modeBtnW + gap);

    if (canMod) {
        drawButton(
            "toggle_mod_logs",
            D2D1::RectF(curRight - modBtnW, rc.top + 3.0f * s, curRight, rc.bottom - 3.0f * s),
            L"ЛОГИ (F6)",
            hud,
            hud.modLogsOpen,
            D2D1::ColorF(0.98f, 0.72f, 0.24f, 1.0f),
            targetBtns
        );
    }

    return rc;
}

// Компактное окно привязки Roblox Bio
D2D1_RECT_F BubbleRenderer::drawBioModal(const OverlayHudState& hud, std::vector<UiButtonRect>& outButtons) {
    float targetBio = hud.bioModalOpen ? 1.0f : 0.0f;
    m_bioAnim += (targetBio - m_bioAnim) * (1.0f - std::exp(-m_frameDt * 24.0f));
    if (std::fabs(targetBio - m_bioAnim) > 0.008f) m_hasActiveAnim = true;
    else m_bioAnim = targetBio;

    if (!hud.bioModalOpen) return D2D1::RectF(0, 0, 0, 0);
    float s = hud.uiScale;
    bool hasSaved = !hud.savedAccounts.empty();
    int shownAccs = std::min((int)hud.savedAccounts.size(), 4);
    float savedSectionH = hasSaved ? (24.0f + shownAccs * 32.0f + 10.0f) * s : 0.0f;

    float w = 500.0f * s;
    float h = 282.0f * s + savedSectionH;
    float slideY = (1.0f - m_bioAnim) * 12.0f * s;
    float x = std::clamp(((float)m_width - w) * 0.5f + hud.bioOffsetX, 4.0f, std::max(4.0f, (float)m_width - w - 4.0f));
    float y = std::clamp(((float)m_height - h) * 0.5f + hud.bioOffsetY + slideY, 4.0f, std::max(4.0f, (float)m_height - h - 4.0f));
    D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);

    D2D1_COLOR_F blue = D2D1::ColorF(0.36f, 0.74f, 1.0f, 1.0f);
    D2D1_COLOR_F grn  = D2D1::ColorF(0.28f, 0.86f, 0.56f, 1.0f);
    D2D1_COLOR_F red  = D2D1::ColorF(0.92f, 0.34f, 0.34f, 1.0f);

    ComPtr<ID2D1SolidColorBrush> brBg, brBorder, brText, brMuted, brInputBg, brAccent, brGreen, brLine;
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.08f, 0.09f, 0.12f, 0.97f), &brBg);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.25f), &brBorder);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.98f, 1.0f, 1.0f), &brText);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.72f, 0.76f, 0.82f, 0.92f), &brMuted);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(0.14f, 0.16f, 0.20f, 0.96f), &brInputBg);
    m_d2dContext->CreateSolidColorBrush(blue, &brAccent);
    m_d2dContext->CreateSolidColorBrush(grn, &brGreen);
    m_d2dContext->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f), &brLine);

    m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.0f * s, 8.0f * s), brBg.Get());
    m_d2dContext->DrawRoundedRectangle(D2D1::RoundedRect(rc, 8.0f * s, 8.0f * s), brBorder.Get(), 1.2f * s);

    float pad = 16.0f * s;
    float cy = y + 12.0f * s;

    std::wstring title = L"Привязка аккаунта Roblox";
    m_d2dContext->DrawText(title.c_str(), (UINT32)title.size(), m_fmtHeader.Get(), D2D1::RectF(x + pad, cy, x + w - pad, cy + 22*s), brText.Get());
    cy += 28.0f * s;

    if (hasSaved) {
        std::wstring savedHdr = L"Твои аккаунты (нажми, чтобы переключиться):";
        m_d2dContext->DrawText(savedHdr.c_str(), (UINT32)savedHdr.size(), m_fmtSmall.Get(), D2D1::RectF(x + pad, cy, x + w - pad, cy + 18*s), brMuted.Get());
        cy += 20.0f * s;

        for (int i = 0; i < shownAccs; ++i) {
            const auto& acc = hud.savedAccounts[i];
            bool isCur = (hud.bioVerified && hud.userId == acc.userId);
            std::wstring lbl = utf8ToWide(acc.username) + L"  (ID: " + utf8ToWide(acc.userId) + L")" + (isCur ? L"  • активен" : L"");
            drawButton(
                "pick_acc_" + acc.userId,
                D2D1::RectF(x + pad, cy, x + w - pad - 36.0f * s, cy + 27.0f * s),
                lbl, hud, isCur, isCur ? grn : blue, outButtons
            );
            drawButton(
                "del_acc_" + acc.userId,
                D2D1::RectF(x + w - pad - 30.0f * s, cy, x + w - pad, cy + 27.0f * s),
                L"X", hud, false, red, outButtons
            );
            cy += 32.0f * s;
        }
        cy += 4.0f * s;
        m_d2dContext->DrawLine(D2D1::Point2F(x + pad, cy), D2D1::Point2F(x + w - pad, cy), brLine.Get(), 1.0f);
        cy += 8.0f * s;
    }

    std::wstring l1 = L"1. Ник в Roblox (нужно быть на сервере):";
    m_d2dContext->DrawText(l1.c_str(), (UINT32)l1.size(), m_fmtSmall.Get(), D2D1::RectF(x + pad, cy, x + w - pad, cy + 18*s), brMuted.Get());
    cy += 20.0f * s;

    D2D1_RECT_F inpRc = D2D1::RectF(x + pad, cy, x + w - 145*s, cy + 30*s);
    outButtons.push_back({"focus_bio_nick", inpRc});
    m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(inpRc, 5.0f*s, 5.0f*s), brInputBg.Get());
    m_d2dContext->DrawRoundedRectangle(D2D1::RoundedRect(inpRc, 5.0f*s, 5.0f*s), hud.bioFocusField == 0 ? brAccent.Get() : brBorder.Get(), hud.bioFocusField == 0 ? 1.4f*s : 1.0f*s);
    std::wstring nickTxt = utf8ToWide(hud.bioUsernameInput) + ((hud.bioFocusField == 0 && hud.caretVisible) ? L"|" : L"");
    m_d2dContext->DrawText(nickTxt.c_str(), (UINT32)nickTxt.size(), m_fmtChat.Get(), D2D1::RectF(inpRc.left + 10*s, inpRc.top + 5*s, inpRc.right - 10*s, inpRc.bottom - 4*s), brText.Get());

    drawButton("request_verify_code", D2D1::RectF(x + w - 135*s, cy, x + w - pad, cy + 30*s), L"Получить код", hud, false, blue, outButtons);
    cy += 34.0f * s;

    std::wstring idHint = hud.userId.empty()
        ? L"Текущий ID: не выбран"
        : (L"Текущий ID: " + utf8ToWide(hud.userId) + (hud.bioVerified ? L"  (подтверждён)" : L"  (ждёт код)"));
    m_d2dContext->DrawText(idHint.c_str(), (UINT32)idHint.size(), m_fmtSmall.Get(), D2D1::RectF(x + pad, cy, x + w - pad, cy + 18*s), hud.bioVerified ? brGreen.Get() : brMuted.Get());
    cy += 24.0f * s;

    std::wstring l2 = L"2. Введи 4-значный код, который появился на экране игры:";
    m_d2dContext->DrawText(l2.c_str(), (UINT32)l2.size(), m_fmtSmall.Get(), D2D1::RectF(x + pad, cy, x + w - pad, cy + 18*s), brMuted.Get());
    cy += 20.0f * s;

    D2D1_RECT_F codeRc = D2D1::RectF(x + pad, cy, x + w - pad, cy + 30*s);
    outButtons.push_back({"focus_bio_code", codeRc});
    m_d2dContext->FillRoundedRectangle(D2D1::RoundedRect(codeRc, 5.0f*s, 5.0f*s), brInputBg.Get());
    m_d2dContext->DrawRoundedRectangle(D2D1::RoundedRect(codeRc, 5.0f*s, 5.0f*s), hud.bioFocusField == 1 ? brGreen.Get() : brBorder.Get(), hud.bioFocusField == 1 ? 1.4f*s : 1.0f*s);
    std::wstring codeTxt = utf8ToWide(hud.verifyCodeInput) + ((hud.bioFocusField == 1 && hud.caretVisible) ? L"|" : L"");
    m_d2dContext->DrawText(codeTxt.c_str(), (UINT32)codeTxt.size(), m_fmtChat.Get(), D2D1::RectF(codeRc.left + 10*s, codeRc.top + 5*s, codeRc.right - 10*s, codeRc.bottom - 4*s), brAccent.Get());
    cy += 38.0f * s;

    if (!hud.bioStatusMsg.empty()) {
        std::wstring st = utf8ToWide(hud.bioStatusMsg);
        m_d2dContext->DrawText(st.c_str(), (UINT32)st.size(), m_fmtSmall.Get(), D2D1::RectF(x + pad, cy, x + w - pad, y + h - 52*s), brText.Get());
    }

    float gap = 10.0f * s;
    float bw = (w - pad * 2.0f - gap) * 0.5f;
    drawButton("verify_bio", D2D1::RectF(x + pad, y + h - 46*s, x + pad + bw, y + h - 14*s), L"Подтвердить (Enter)", hud, true, grn, outButtons);
    drawButton("close_bio",  D2D1::RectF(x + pad + bw + gap, y + h - 46*s, x + w - pad, y + h - 14*s), L"Закрыть (Esc)", hud, false, red, outButtons);
    return rc;
}

void BubbleRenderer::renderFrame(
    const std::vector<RenderBubbleItem>& spatialBubbles,
    const std::vector<AnimatedBubble>& chatHistory,
    const std::vector<AnimatedBubble>& radioHistory,
    const OverlayHudState& hud)
{
    if (!m_ready) return;

    auto animNow = std::chrono::steady_clock::now();
    if (!m_animTimeInit) {
        m_lastAnimTime = animNow;
        m_animTimeInit = true;
        m_frameDt = 0.016f;
    } else {
        m_frameDt = std::clamp(std::chrono::duration<float>(animNow - m_lastAnimTime).count(), 0.001f, 0.05f);
        m_lastAnimTime = animNow;
    }
    m_hasActiveAnim = false;

    m_d2dContext->BeginDraw();
    m_d2dContext->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // 1. 3D-пузыри над головами персонажей (с сортировкой по глубине и стеком)
    std::vector<RenderBubbleItem> sorted = spatialBubbles;
    std::stable_sort(sorted.begin(), sorted.end(), [](const RenderBubbleItem& a, const RenderBubbleItem& b) {
        return a.depth > b.depth;
    });

    std::unordered_map<std::string, float> stackOffsets;
    std::unordered_map<std::string, int> stackIndex;
    for (auto it = sorted.rbegin(); it != sorted.rend(); ++it) {
        float& offset = stackOffsets[it->bubble.senderId];
        int idx = stackIndex[it->bubble.senderId]++;
        float glideFactor = (idx == 0) ? 1.0f : std::clamp(it->bubble.smoothStackY / (float)idx, 0.25f, 1.0f);
        float usedH = drawSpatialBubble(*it, offset * glideFactor, idx == 0, hud.uiScale, hud.opacity);
        offset += usedH;
    }

    // 2. Строка ввода (без окна истории) + панель логов для модераторов + верхняя плашка + Bio-модалка
    std::vector<UiButtonRect> frameButtons;
    std::vector<UiButtonRect> dragPanels;

    D2D1_RECT_F radioFullRc{};
    D2D1_RECT_F radioDragRc = drawRadioOverlay(radioHistory, hud, frameButtons, radioFullRc);
    D2D1_RECT_F inputRc     = drawInputBar(hud, frameButtons);
    D2D1_RECT_F modLogRc    = drawModLogsModal(chatHistory, hud, frameButtons);
    D2D1_RECT_F pillRc      = drawTopPill(hud, frameButtons);
    drawToast(hud);
    D2D1_RECT_F bioRc       = drawBioModal(hud, frameButtons);

    if (hud.bioModalOpen) {
        if (bioRc.right > bioRc.left) dragPanels.push_back({"bio", bioRc});
    } else {
        if (radioDragRc.right > radioDragRc.left) dragPanels.push_back({"radio", radioDragRc});
        if (inputRc.right > inputRc.left)         dragPanels.push_back({"chat", inputRc});
        if (modLogRc.right > modLogRc.left)       dragPanels.push_back({"modlog", modLogRc});
        if (pillRc.right > pillRc.left)           dragPanels.push_back({"pill", pillRc});
    }

    {
        std::lock_guard<std::mutex> lock(m_btnMutex);
        m_buttons = std::move(frameButtons);
        m_dragPanels = std::move(dragPanels);
        m_lastRadioRect = radioFullRc;
        m_lastChatRect = (modLogRc.right > modLogRc.left) ? modLogRc : inputRc;
    }

    HRESULT hr = m_d2dContext->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        createTargetBitmap();
    }
    m_swapChain->Present(0, 0);
}

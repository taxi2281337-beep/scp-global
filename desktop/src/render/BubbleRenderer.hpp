#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <mutex>
#include <unordered_map>
#include <chrono>
#include "render/BubbleAnimator.hpp"
#include "core/Config.hpp"

struct RenderBubbleItem {
    AnimatedBubble bubble;
    float anchorX = 0.0f;
    float anchorY = 0.0f;
    float scale = 1.0f;
    float depth = 10.0f;
};

struct UiButtonRect {
    std::string id;
    D2D1_RECT_F rect;
};

struct OverlayHudState {
    bool serverOnline = false;
    unsigned long lastHttpStatus = 0;
    unsigned long lastWinError = 0;
    bool bioVerified = false;
    bool isModerator = false;
    bool isOwner = false;
    bool native3dMode = false;
    bool serverSupportsNative3d = false;
    bool hasRadio = false;
    bool holdingRadio = false;
    bool forceRadioOverlay = false;
    bool radioCollapsed = false;
    bool radioInputMode = false;
    int radioScrollOffset = 0;
    std::string verifiedUsername;
    std::string userId;

    bool inputOpen = false;
    std::wstring inputText;
    size_t inputCaret = 0;
    bool caretVisible = true;
    std::string lastSendError;

    bool bioModalOpen = false;
    bool editHoverMode = false;
    std::string bioUsernameInput;
    std::string bioCode;
    std::string verifyCodeInput;
    int bioFocusField = 0; // 0 = ник, 1 = 4-значный код
    std::string bioStatusMsg;
    std::vector<SavedAccount> savedAccounts;

    float uiScale = 1.0f;
    float opacity = 0.96f;
    bool showChatBox = true;
    bool modLogsOpen = false;
    int modLogScrollOffset = 0;
    float chatActivityAlpha = 1.0f;
    std::string toastMsg;
    float toastAlpha = 0.0f;

    float chatOffsetX = 0.0f;
    float chatOffsetY = 0.0f;
    float pillOffsetX = 0.0f;
    float pillOffsetY = 0.0f;
    float bioOffsetX = 0.0f;
    float bioOffsetY = 0.0f;
    float modLogOffsetX = 0.0f;
    float modLogOffsetY = 0.0f;
    float radioOffsetX = 0.0f;
    float radioOffsetY = 0.0f;

    std::string draggingPanel;
    float mouseX = -1.0f;
    float mouseY = -1.0f;
};

class BubbleRenderer {
public:
    BubbleRenderer() = default;
    ~BubbleRenderer();

    bool initialize(HWND hwnd, int width, int height);
    void resize(int width, int height);
    void renderFrame(
        const std::vector<RenderBubbleItem>& spatialBubbles,
        const std::vector<AnimatedBubble>& chatHistory,
        const std::vector<AnimatedBubble>& radioHistory,
        const OverlayHudState& hud
    );

    std::string hitTest(float x, float y) const;
    std::string hitTestDragPanel(float x, float y) const;
    bool isPointInInteractivePanel(float x, float y) const;
    D2D1_RECT_F getChatBoxRect() const;
    bool isPointInRadioPanel(float x, float y) const;
    bool hasActiveUiAnimations() const { return m_hasActiveAnim; }
    size_t moveCaretVertical(const std::wstring& text, size_t caret, int dir, float uiScale) const;
    size_t moveCaretLineBoundary(const std::wstring& text, size_t caret, bool toEnd, float uiScale) const;
    size_t hitTestInputCaret(const std::wstring& text, float screenX, float screenY, float uiScale) const;

private:
    Microsoft::WRL::ComPtr<ID3D11Device> m_d3dDevice;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_d3dContext;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
    Microsoft::WRL::ComPtr<IDCompositionDevice> m_dcompDevice;
    Microsoft::WRL::ComPtr<IDCompositionTarget> m_dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> m_dcompVisual;

    Microsoft::WRL::ComPtr<ID2D1Factory1> m_d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1Device> m_d2dDevice;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_d2dContext;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_d2dTarget;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtChat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtBubble;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtHeader;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtSmall;

    mutable std::mutex m_btnMutex;
    std::vector<UiButtonRect> m_buttons;
    std::vector<UiButtonRect> m_dragPanels;
    D2D1_RECT_F m_lastChatRect{};
    D2D1_POINT_2F m_lastInputTextOrigin{0.0f, 0.0f};
    float m_lastInputScrollY = 0.0f;
    float m_lastInputMaxWidth = 377.0f;
    D2D1_RECT_F m_lastRadioRect{};

    int m_width = 1;
    int m_height = 1;
    bool m_ready = false;

    std::chrono::steady_clock::time_point m_lastAnimTime{};
    bool m_animTimeInit = false;
    float m_frameDt = 0.016f;
    std::unordered_map<std::string, float> m_hoverAnim;
    float m_inputBarHAnim = 0.0f;
    float m_inputFocusAnim = 0.0f;
    float m_bioAnim = 0.0f;
    float m_toastSlideAnim = 0.0f;
    bool m_hasActiveAnim = false;

    bool createTargetBitmap();
    Microsoft::WRL::ComPtr<IDWriteTextLayout> createInputLayout(const std::wstring& text, float uiScale, float overrideMaxW = 0.0f) const;
    static D2D1_COLOR_F getPlayerNameColor(const std::string& name);
    static std::wstring utf8ToWide(const std::string& s);

    void drawButton(
        const std::string& id,
        const D2D1_RECT_F& rc,
        const std::wstring& label,
        const OverlayHudState& hud,
        bool active,
        D2D1_COLOR_F accent,
        std::vector<UiButtonRect>& outButtons
    );

    float drawSpatialBubble(const RenderBubbleItem& item, float stackOffsetY, bool isBottomInStack, float baseUiScale, float baseOpacity);
    D2D1_RECT_F drawInputBar(const OverlayHudState& hud, std::vector<UiButtonRect>& outButtons);
    D2D1_RECT_F drawRadioOverlay(const std::vector<AnimatedBubble>& radioHistory, const OverlayHudState& hud, std::vector<UiButtonRect>& outButtons, D2D1_RECT_F& outFullRect);
    D2D1_RECT_F drawModLogsModal(const std::vector<AnimatedBubble>& chatHistory, const OverlayHudState& hud, std::vector<UiButtonRect>& outButtons);
    void drawToast(const OverlayHudState& hud);
    D2D1_RECT_F drawTopPill(const OverlayHudState& hud, std::vector<UiButtonRect>& outButtons);
    D2D1_RECT_F drawBioModal(const OverlayHudState& hud, std::vector<UiButtonRect>& outButtons);
};

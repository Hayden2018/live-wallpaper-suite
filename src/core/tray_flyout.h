#pragma once

// core/tray_flyout.h
// Data-driven Windows 11 Acrylic + Direct2D Fluent tray flyout for LiveWallpaperSuite.
// Renders:
//   - Top header: Active wallpaper name + Reset button
//   - Scene Switcher Card: Clean 2-row Pill Grid (4x2)
//   - Dynamic Scene Cards (Card 0 Visuals + optional Card 1 Secondary/Audio)
//     built automatically from the active scene's SceneDescriptor!
//   - Bottom Stop / Resume Wallpaper Fluent button

#include "core/wallpaper_scene.h"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace suite {

struct SwitcherEntry {
    SceneId id = SceneId::LakesideCampfire;
    std::wstring shortLabel;
    bool available = false;
};

class TrayFlyout {
public:
    using SceneSwitchCb  = std::function<void(SceneId newScene)>;
    using ParamsChangeCb = std::function<void(const SceneParams& updated, bool commitToDisk)>;
    using ResetCb        = std::function<void()>;
    using ActionCb       = std::function<void(const std::string& actionKey)>;
    using ToggleStopCb   = std::function<void()>;

    bool Create(HINSTANCE hInstance, HWND ownerHwnd,
                const std::vector<SwitcherEntry>& switcherEntries,
                SceneSwitchCb onSwitchScene,
                ParamsChangeCb onParamsChange,
                ResetCb onReset,
                ActionCb onAction,
                ToggleStopCb onToggleStop);

    void SetActiveScene(const SceneDescriptor& desc, const SceneParams& params, bool audioAutoMuted);
    void UpdateDynamicState(const SceneParams& params, bool audioAutoMuted);
    void SetStoppedState(bool isStopped);

    void ShowNearCursor();
    void Hide();
    void ToggleNearCursor();
    bool IsVisible() const;
    void Destroy();

private:
    struct ControlHitBox {
        int controlIdx = -1;
        ControlType type = ControlType::Slider;
        D2D1_RECT_F hitRect{};
        D2D1_RECT_F trackRect{};             // Slider track or Toggle switch rect
        std::vector<D2D1_RECT_F> pillRects;  // PillGroup individual option rects
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void LoadAccentColor();
    void ComputeLayout();
    void ResizeWindowToFit(bool keepAnchoredBottom);
    bool EnsureD2DResources();
    void DiscardRenderTarget();
    void Render();

    bool IsControlEnabled(const ControlSpec& c) const;
    void UpdateSliderFromDipX(int hitIdx, float dipX);
    static bool HitRect(const D2D1_RECT_F& r, float x, float y);

    HWND m_hwnd = nullptr;
    float m_dpiScale = 1.0f;
    float m_dipW = 444.0f;
    float m_dipH = 480.0f;

    std::vector<SwitcherEntry> m_switcher;
    SceneDescriptor m_desc{};
    SceneParams m_params{};
    bool m_audioAutoMuted = false;
    bool m_isStopped = false;

    SceneSwitchCb  m_onSwitchScene;
    ParamsChangeCb m_onParamsChange;
    ResetCb        m_onReset;
    ActionCb       m_onAction;
    ToggleStopCb   m_onToggleStop;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwriteFactory;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> m_rt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtLabel;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtValue;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtCaption;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtBtn;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtPill;

    D2D1_COLOR_F m_accent      = D2D1::ColorF(0.28f, 0.78f, 0.98f, 1.0f);
    D2D1_COLOR_F m_accentHover = D2D1::ColorF(0.42f, 0.86f, 1.00f, 1.0f);

    D2D1_RECT_F m_resetBtn{};
    D2D1_RECT_F m_cardSwitcher{};
    std::vector<D2D1_RECT_F> m_switcherPills;
    D2D1_RECT_F m_card0{};
    D2D1_RECT_F m_card1{};
    bool m_hasCard1 = false;
    D2D1_RECT_F m_hintRect{};
    D2D1_RECT_F m_stopBtn{};
    std::vector<ControlHitBox> m_hitBoxes;

    int m_activeSliderHitIdx = -1;
    int m_hoverSwitcherIdx = -1;
    int m_hoverControlHitIdx = -1;
    int m_hoverSubPillIdx = -1;
    bool m_hoverResetBtn = false;
    bool m_hoverStopBtn = false;
};

} // namespace suite

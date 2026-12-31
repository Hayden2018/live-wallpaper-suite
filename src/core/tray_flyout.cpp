// core/tray_flyout.cpp
// Data-driven Windows 11 Acrylic + Direct2D Fluent tray flyout.

#include "core/tray_flyout.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

constexpr wchar_t FLYOUT_CLASS[] = L"LiveWallpaperSuiteFluentFlyoutWnd";

float SrgbToLinear(float c) { return std::pow(std::clamp(c, 0.0f, 1.0f), 2.2f); }
float LinearToSrgb(float c) { return std::pow(std::clamp(c, 0.0f, 1.0f), 1.0f / 2.2f); }

D2D1_COLOR_F LiftAccentForDarkMode(uint8_t r8, uint8_t g8, uint8_t b8, float liftAmount) {
    float r = r8 / 255.0f, g = g8 / 255.0f, b = b8 / 255.0f;
    float luma = 0.2126f * SrgbToLinear(r) + 0.7152f * SrgbToLinear(g) + 0.0722f * SrgbToLinear(b);
    float boost = (luma < 0.25f) ? std::max(liftAmount, 0.36f) : liftAmount;
    r = LinearToSrgb(SrgbToLinear(r) + (1.0f - SrgbToLinear(r)) * boost);
    g = LinearToSrgb(SrgbToLinear(g) + (1.0f - SrgbToLinear(g)) * boost);
    b = LinearToSrgb(SrgbToLinear(b) + (1.0f - SrgbToLinear(b)) * boost);
    return D2D1::ColorF(r, g, b, 1.0f);
}

} // namespace

void TrayFlyout::LoadAccentColor() {
    m_accent      = D2D1::ColorF(0.32f, 0.78f, 0.98f, 1.0f);
    m_accentHover = D2D1::ColorF(0.46f, 0.86f, 1.00f, 1.0f);

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        DWORD abgr = 0, size = sizeof(abgr);
        if (RegQueryValueExW(key, L"AccentColor", nullptr, nullptr, reinterpret_cast<BYTE*>(&abgr), &size) == ERROR_SUCCESS) {
            uint8_t r = static_cast<uint8_t>(abgr & 0xFF);
            uint8_t g = static_cast<uint8_t>((abgr >> 8) & 0xFF);
            uint8_t b = static_cast<uint8_t>((abgr >> 16) & 0xFF);
            m_accent      = LiftAccentForDarkMode(r, g, b, 0.24f);
            m_accentHover = LiftAccentForDarkMode(r, g, b, 0.38f);
        }
        RegCloseKey(key);
    }
}

bool TrayFlyout::Create(HINSTANCE hInstance, HWND ownerHwnd,
                        const std::vector<SwitcherEntry>& switcherEntries,
                        SceneSwitchCb onSwitchScene,
                        ParamsChangeCb onParamsChange,
                        ResetCb onReset,
                        ActionCb onAction,
                        ToggleStopCb onToggleStop) {
    m_switcher = switcherEntries;
    m_onSwitchScene  = std::move(onSwitchScene);
    m_onParamsChange = std::move(onParamsChange);
    m_onReset        = std::move(onReset);
    m_onAction       = std::move(onAction);
    m_onToggleStop   = std::move(onToggleStop);

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(m_dwriteFactory.GetAddressOf()));
    if (!m_d2dFactory || !m_dwriteFactory) return false;

    auto makeFmt = [&](const wchar_t* face, float size, DWRITE_FONT_WEIGHT weight,
                       DWRITE_TEXT_ALIGNMENT align, ComPtr<IDWriteTextFormat>& out) {
        m_dwriteFactory->CreateTextFormat(
            face, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            size, L"en-us", &out);
        if (out) {
            out->SetTextAlignment(align);
            out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    };

    makeFmt(L"Segoe UI Variable Display", 15.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING,  m_fmtTitle);
    makeFmt(L"Segoe UI Variable Text",    13.0f, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING,  m_fmtLabel);
    makeFmt(L"Segoe UI Variable Text",    12.2f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, m_fmtValue);
    makeFmt(L"Segoe UI Variable Small",   11.0f, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING,  m_fmtCaption);
    makeFmt(L"Segoe UI Variable Text",    12.0f, DWRITE_FONT_WEIGHT_MEDIUM,    DWRITE_TEXT_ALIGNMENT_CENTER,   m_fmtBtn);
    makeFmt(L"Segoe UI Variable Small",   11.2f, DWRITE_FONT_WEIGHT_MEDIUM,    DWRITE_TEXT_ALIGNMENT_CENTER,   m_fmtPill);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = FLYOUT_CLASS;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        FLYOUT_CLASS,
        L"Live Wallpaper Suite",
        WS_POPUP,
        0, 0, 444, 520,
        ownerHwnd, nullptr, hInstance, this);
    if (!m_hwnd) return false;

    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
    DWORD cornerPref = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    DWORD backdrop = 3; // DWMSBT_TRANSIENTWINDOW (Windows 11 Acrylic)
    DwmSetWindowAttribute(m_hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    COLORREF borderCol = RGB(74, 82, 96);
    DwmSetWindowAttribute(m_hwnd, DWMWA_BORDER_COLOR, &borderCol, sizeof(borderCol));

    MARGINS margins{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(m_hwnd, &margins);

    LoadAccentColor();
    ComputeLayout();
    return true;
}

void TrayFlyout::SetActiveScene(const SceneDescriptor& desc, const SceneParams& params, bool audioAutoMuted) {
    m_desc = desc;
    m_params = params;
    m_audioAutoMuted = audioAutoMuted;
    m_activeSliderHitIdx = -1;
    m_hoverControlHitIdx = -1;
    m_hoverSubPillIdx = -1;

    ComputeLayout();
    if (IsVisible()) {
        ResizeWindowToFit(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void TrayFlyout::UpdateDynamicState(const SceneParams& params, bool audioAutoMuted) {
    m_params = params;
    m_audioAutoMuted = audioAutoMuted;
    if (IsVisible()) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void TrayFlyout::SetStoppedState(bool isStopped) {
    if (m_isStopped == isStopped) return;
    m_isStopped = isStopped;
    if (IsVisible()) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void TrayFlyout::ComputeLayout() {
    UINT dpi = m_hwnd ? GetDpiForWindow(m_hwnd) : 96;
    m_dpiScale = static_cast<float>(dpi) / 96.0f;

    m_dipW = 444.0f;
    const float pad = 14.0f;
    const float inner = 12.0f;

    // Header Reset button
    m_resetBtn = D2D1::RectF(m_dipW - pad - 58.0f, 12.0f, m_dipW - pad, 36.0f);

    // Scene Switcher Card: clean 2-row pill grid (4 top + 3 bottom)
    const float swTop = 46.0f;
    const float swPillH = 28.0f;
    const float swRowGap = 6.0f;
    const float swColGap = 6.0f;
    const float swH = 10.0f + swPillH * 2.0f + swRowGap + 10.0f;
    m_cardSwitcher = D2D1::RectF(pad, swTop, m_dipW - pad, swTop + swH);

    m_switcherPills.clear();
    m_switcherPills.resize(m_switcher.size());
    const float swInnerW = (m_cardSwitcher.right - m_cardSwitcher.left) - inner * 2.0f;
    const int topCount = std::min<int>(4, static_cast<int>(m_switcher.size()));
    const int botCount = std::max<int>(0, static_cast<int>(m_switcher.size()) - topCount);

    if (topCount > 0) {
        float w = (swInnerW - swColGap * (topCount - 1)) / static_cast<float>(topCount);
        float y0 = m_cardSwitcher.top + 10.0f;
        for (int i = 0; i < topCount; ++i) {
            float x0 = m_cardSwitcher.left + inner + i * (w + swColGap);
            m_switcherPills[i] = D2D1::RectF(x0, y0, x0 + w, y0 + swPillH);
        }
    }
    if (botCount > 0) {
        float w = (swInnerW - swColGap * (botCount - 1)) / static_cast<float>(botCount);
        float y0 = m_cardSwitcher.top + 10.0f + swPillH + swRowGap;
        for (int i = 0; i < botCount; ++i) {
            float x0 = m_cardSwitcher.left + inner + i * (w + swColGap);
            m_switcherPills[topCount + i] = D2D1::RectF(x0, y0, x0 + w, y0 + swPillH);
        }
    }

    // Dynamic Scene Cards (Card 0 & optional Card 1)
    m_hitBoxes.clear();
    m_hasCard1 = false;
    for (const auto& c : m_desc.controls) {
        if (c.cardIndex == 1) { m_hasCard1 = true; break; }
    }

    auto layoutCard = [&](int cardIdx, float topY, bool withHint, D2D1_RECT_F& outCardRect) -> float {
        const float leftX  = pad + inner;
        const float rightX = m_dipW - pad - inner;
        float curY = topY + 12.0f;

        for (int ci = 0; ci < static_cast<int>(m_desc.controls.size()); ++ci) {
            const auto& c = m_desc.controls[ci];
            if (c.cardIndex != cardIdx) continue;

            ControlHitBox hb{};
            hb.controlIdx = ci;
            hb.type = c.type;

            if (c.type == ControlType::PillGroup) {
                const bool hasLabel = !c.label.empty();
                if (hasLabel) curY += 18.0f;
                const float pillH = 29.0f;
                const float gap = 6.0f;
                int n = std::max(1, static_cast<int>(c.options.size()));
                float w = (rightX - leftX - gap * (n - 1)) / static_cast<float>(n);
                hb.pillRects.resize(n);
                for (int k = 0; k < n; ++k) {
                    float px = leftX + k * (w + gap);
                    hb.pillRects[k] = D2D1::RectF(px, curY, px + w, curY + pillH);
                }
                hb.hitRect = D2D1::RectF(leftX, curY, rightX, curY + pillH);
                curY += pillH + 12.0f;
            } else if (c.type == ControlType::Slider) {
                float trackY = curY + 22.0f;
                hb.trackRect = D2D1::RectF(leftX, trackY, rightX, trackY + 4.0f);
                hb.hitRect   = D2D1::RectF(leftX - 8.0f, trackY - 14.0f, rightX + 8.0f, trackY + 15.0f);
                curY += 47.0f;
            } else if (c.type == ControlType::Toggle) {
                const bool hasSub = !c.onSubtitle.empty() || !c.offSubtitle.empty();
                const float rowH = hasSub ? 38.0f : 28.0f;
                float swY = curY + (rowH - 20.0f) * 0.5f;
                hb.trackRect = D2D1::RectF(rightX - 42.0f, swY, rightX, swY + 20.0f);
                hb.hitRect   = D2D1::RectF(leftX, curY, rightX, curY + rowH);
                curY += rowH + 10.0f;
            } else if (c.type == ControlType::ActionButton) {
                const float btnH = 30.0f;
                hb.hitRect = D2D1::RectF(leftX, curY, rightX, curY + btnH);
                curY += btnH + 10.0f;
            }
            m_hitBoxes.push_back(std::move(hb));
        }

        if (withHint && !m_desc.interactionHint.empty()) {
            m_hintRect = D2D1::RectF(leftX, curY - 2.0f, rightX, curY + 16.0f);
            curY += 20.0f;
        } else if (withHint) {
            m_hintRect = D2D1::RectF(0, 0, 0, 0);
        }

        float bottomY = curY + 4.0f;
        outCardRect = D2D1::RectF(pad, topY, m_dipW - pad, bottomY);
        return bottomY;
    };

    float nextY = m_cardSwitcher.bottom + 9.0f;
    nextY = layoutCard(0, nextY, true, m_card0);

    if (m_hasCard1) {
        nextY += 9.0f;
        nextY = layoutCard(1, nextY, false, m_card1);
    }

    // Bottom full-width Stop / Resume Wallpaper Fluent button
    const float stopBtnTop = nextY + 9.0f;
    const float stopBtnH = 34.0f;
    m_stopBtn = D2D1::RectF(pad, stopBtnTop, m_dipW - pad, stopBtnTop + stopBtnH);

    m_dipH = m_stopBtn.bottom + pad;
}

void TrayFlyout::ResizeWindowToFit(bool keepAnchoredBottom) {
    if (!m_hwnd) return;
    int pxW = static_cast<int>(std::lround(m_dipW * m_dpiScale));
    int pxH = static_cast<int>(std::lround(m_dipH * m_dpiScale));

    RECT cur{};
    GetWindowRect(m_hwnd, &cur);
    POINT anchor{(cur.left + cur.right) / 2, cur.bottom};
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    const RECT work = mi.rcWork;
    const int margin = static_cast<int>(std::lround(12.0f * m_dpiScale));

    int x = cur.left;
    int y = keepAnchoredBottom ? (cur.bottom - pxH) : cur.top;
    x = std::clamp<int>(x, work.left + margin, work.right - pxW - margin);
    y = std::clamp<int>(y, work.top + margin, work.bottom - pxH - margin);

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_NOACTIVATE);
    if (m_rt) {
        m_rt->Resize(D2D1::SizeU(static_cast<UINT>(pxW), static_cast<UINT>(pxH)));
        m_rt->SetDpi(96.0f * m_dpiScale, 96.0f * m_dpiScale);
    }
}

bool TrayFlyout::EnsureD2DResources() {
    if (m_rt) return true;
    if (!m_d2dFactory || !m_hwnd) return false;

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    D2D1_SIZE_U size = D2D1::SizeU(
        std::max<UINT>(1, static_cast<UINT>(rc.right - rc.left)),
        std::max<UINT>(1, static_cast<UINT>(rc.bottom - rc.top)));

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f * m_dpiScale, 96.0f * m_dpiScale);

    HRESULT hr = m_d2dFactory->CreateHwndRenderTarget(rtProps, D2D1::HwndRenderTargetProperties(m_hwnd, size), &m_rt);
    if (SUCCEEDED(hr) && m_rt) {
        m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        m_rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }
    return SUCCEEDED(hr);
}

void TrayFlyout::DiscardRenderTarget() { m_rt.Reset(); }

void TrayFlyout::ShowNearCursor() {
    if (!m_hwnd) return;
    m_hoverResetBtn = false;
    m_hoverStopBtn = false;
    m_hoverSwitcherIdx = -1;
    m_hoverControlHitIdx = -1;
    m_hoverSubPillIdx = -1;
    LoadAccentColor();
    ComputeLayout();

    int pxW = static_cast<int>(std::lround(m_dipW * m_dpiScale));
    int pxH = static_cast<int>(std::lround(m_dipH * m_dpiScale));

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    const RECT work = mi.rcWork;

    const int margin = static_cast<int>(std::lround(12.0f * m_dpiScale));
    int x = pt.x - pxW / 2;
    int y = work.bottom - pxH - margin;
    if (pt.y < work.top + static_cast<int>(80 * m_dpiScale)) y = work.top + margin;

    x = std::clamp<int>(x, work.left + margin, work.right - pxW - margin);
    y = std::clamp<int>(y, work.top + margin, work.bottom - pxH - margin);

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_SHOWWINDOW);
    if (m_rt) {
        m_rt->Resize(D2D1::SizeU(static_cast<UINT>(pxW), static_cast<UINT>(pxH)));
        m_rt->SetDpi(96.0f * m_dpiScale, 96.0f * m_dpiScale);
    }
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void TrayFlyout::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        m_activeSliderHitIdx = -1;
        m_hoverResetBtn = false;
        m_hoverStopBtn = false;
        m_hoverSwitcherIdx = -1;
        m_hoverControlHitIdx = -1;
        m_hoverSubPillIdx = -1;
        ReleaseCapture();
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

void TrayFlyout::ToggleNearCursor() {
    if (IsVisible()) Hide();
    else ShowNearCursor();
}

bool TrayFlyout::IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

void TrayFlyout::Destroy() {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    DiscardRenderTarget();
    m_fmtPill.Reset(); m_fmtBtn.Reset(); m_fmtCaption.Reset();
    m_fmtValue.Reset(); m_fmtLabel.Reset(); m_fmtTitle.Reset();
    m_dwriteFactory.Reset(); m_d2dFactory.Reset();
}

bool TrayFlyout::HitRect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

bool TrayFlyout::IsControlEnabled(const ControlSpec& c) const {
    if (c.enabledByToggleKey.empty()) return true;
    return m_params.GetBool(c.enabledByToggleKey, true);
}

void TrayFlyout::UpdateSliderFromDipX(int hitIdx, float dipX) {
    if (hitIdx < 0 || hitIdx >= static_cast<int>(m_hitBoxes.size())) return;
    const auto& hb = m_hitBoxes[hitIdx];
    const auto& c = m_desc.controls[hb.controlIdx];
    if (!IsControlEnabled(c)) return;

    float t = std::clamp((dipX - hb.trackRect.left) / std::max(1.0f, hb.trackRect.right - hb.trackRect.left), 0.0f, 1.0f);
    if (c.hasCenterDetent && std::fabs(t - 0.50f) < 0.030f) t = 0.50f;
    if (t < 0.015f) t = 0.0f;

    m_params.Set(c.key, t);
    Render();
    ValidateRect(m_hwnd, nullptr);
    if (m_onParamsChange) m_onParamsChange(m_params, false);
}

void TrayFlyout::Render() {
    if (!EnsureD2DResources()) return;

    m_rt->BeginDraw();
    m_rt->Clear(D2D1::ColorF(0.055f, 0.068f, 0.095f, 0.62f));

    ComPtr<ID2D1SolidColorBrush> brTextPri, brTextSec, brTextDim, brCardFill, brCardBorder;
    ComPtr<ID2D1SolidColorBrush> brBtnFill, brBtnHover, brTrackBg, brAccent, brAccentHov, brAccentSoft;
    ComPtr<ID2D1SolidColorBrush> brThumbOuter, brThumbBorder, brKnob, brTick;

    m_rt->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.97f, 0.99f, 1.0f), &brTextPri);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0.76f, 0.81f, 0.88f, 0.92f), &brTextSec);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0.60f, 0.66f, 0.75f, 0.72f), &brTextDim);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.055f), &brCardFill);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.095f), &brCardBorder);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.065f), &brBtnFill);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.130f), &brBtnHover);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f), &brTrackBg);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f), &brTick);
    m_rt->CreateSolidColorBrush(m_accent, &brAccent);
    m_rt->CreateSolidColorBrush(m_accentHover, &brAccentHov);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_accent.r, m_accent.g, m_accent.b, 0.24f), &brAccentSoft);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0.22f, 0.25f, 0.30f, 1.0f), &brThumbOuter);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f), &brThumbBorder);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0.98f, 0.98f, 1.00f, 1.0f), &brKnob);

    // Header Title + Reset
    D2D1_RECT_F titleRc = D2D1::RectF(16.0f, 10.0f, m_resetBtn.left - 8.0f, 38.0f);
    const std::wstring& title = m_desc.displayName.empty() ? std::wstring(L"Live Wallpaper Suite") : m_desc.displayName;
    m_rt->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), m_fmtTitle.Get(), titleRc, brTextPri.Get());

    {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(m_resetBtn, 5.0f, 5.0f);
        m_rt->FillRoundedRectangle(rr, m_hoverResetBtn ? brBtnHover.Get() : brBtnFill.Get());
        m_rt->DrawRoundedRectangle(rr, brCardBorder.Get(), 1.0f);
        m_rt->DrawTextW(L"Reset", 5, m_fmtBtn.Get(), m_resetBtn, brTextPri.Get());
    }

    auto drawCard = [&](const D2D1_RECT_F& r) {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 8.0f, 8.0f);
        m_rt->FillRoundedRectangle(rr, brCardFill.Get());
        m_rt->DrawRoundedRectangle(rr, brCardBorder.Get(), 1.0f);
    };

    drawCard(m_cardSwitcher);
    drawCard(m_card0);
    if (m_hasCard1) drawCard(m_card1);

    // 2-Row Scene Switcher Pill Grid (4 top + 3 bottom)
    for (size_t i = 0; i < m_switcher.size() && i < m_switcherPills.size(); ++i) {
        const auto& sw = m_switcher[i];
        const auto& pr = m_switcherPills[i];
        bool selected = (sw.id == m_desc.id);
        bool hovered  = (static_cast<int>(i) == m_hoverSwitcherIdx) && sw.available;

        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(pr, 14.0f, 14.0f);
        if (selected) {
            m_rt->FillRoundedRectangle(rr, brAccentSoft.Get());
            m_rt->DrawRoundedRectangle(rr, brAccent.Get(), 1.35f);
        } else {
            m_rt->FillRoundedRectangle(rr, hovered ? brBtnHover.Get() : brBtnFill.Get());
            m_rt->DrawRoundedRectangle(rr, brCardBorder.Get(), 1.0f);
        }
        ID2D1SolidColorBrush* txtBr = !sw.available ? brTextDim.Get()
                                    : (selected ? brTextPri.Get() : brTextSec.Get());
        m_rt->DrawTextW(sw.shortLabel.c_str(), static_cast<UINT32>(sw.shortLabel.size()),
                        m_fmtPill.Get(), pr, txtBr);
    }

    // Dynamic Scene Controls
    for (int hi = 0; hi < static_cast<int>(m_hitBoxes.size()); ++hi) {
        const auto& hb = m_hitBoxes[hi];
        const auto& c = m_desc.controls[hb.controlIdx];
        const bool enabled = IsControlEnabled(c);

        if (c.type == ControlType::PillGroup) {
            if (!c.label.empty()) {
                D2D1_RECT_F lblRc = D2D1::RectF(hb.hitRect.left, hb.hitRect.top - 19.0f,
                                                hb.hitRect.right, hb.hitRect.top - 2.0f);
                m_rt->DrawTextW(c.label.c_str(), static_cast<UINT32>(c.label.size()),
                                m_fmtLabel.Get(), lblRc, brTextPri.Get());
            }
            int curIdx = m_params.GetInt(c.key, static_cast<int>(c.defaultVal));
            for (int k = 0; k < static_cast<int>(c.options.size()) && k < static_cast<int>(hb.pillRects.size()); ++k) {
                const auto& opt = c.options[k];
                const auto& pr = hb.pillRects[k];
                bool selected = (curIdx == k);
                bool hovered  = (m_hoverControlHitIdx == hi && m_hoverSubPillIdx == k);

                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(pr, 14.0f, 14.0f);
                if (selected) {
                    m_rt->FillRoundedRectangle(rr, brAccentSoft.Get());
                    m_rt->DrawRoundedRectangle(rr, brAccent.Get(), 1.3f);
                } else {
                    m_rt->FillRoundedRectangle(rr, hovered ? brBtnHover.Get() : brBtnFill.Get());
                    m_rt->DrawRoundedRectangle(rr, brCardBorder.Get(), 1.0f);
                }

                D2D1_RECT_F txtRc = pr;
                if (opt.hasDot) {
                    ComPtr<ID2D1SolidColorBrush> brDot;
                    m_rt->CreateSolidColorBrush(D2D1::ColorF(opt.dotR, opt.dotG, opt.dotB, 1.0f), &brDot);
                    float cy = 0.5f * (pr.top + pr.bottom);
                    m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pr.left + 12.0f, cy), 3.8f, 3.8f), brDot.Get());
                    txtRc.left += 16.0f;
                    txtRc.right -= 4.0f;
                }
                m_rt->DrawTextW(opt.label.c_str(), static_cast<UINT32>(opt.label.size()),
                                m_fmtPill.Get(), txtRc, selected ? brTextPri.Get() : brTextSec.Get());
            }
        } else if (c.type == ControlType::Slider) {
            float val = std::clamp(m_params.Get(c.key, c.defaultVal), 0.0f, 1.0f);
            float labelTop = hb.trackRect.top - 22.0f;
            D2D1_RECT_F lblRc = D2D1::RectF(hb.trackRect.left, labelTop, hb.trackRect.right - 105.0f, labelTop + 17.0f);
            D2D1_RECT_F valRc = D2D1::RectF(hb.trackRect.right - 110.0f, labelTop, hb.trackRect.right, labelTop + 17.0f);

            std::wstring valStr;
            if (c.formatValue) {
                valStr = c.formatValue(val, m_params);
            } else {
                wchar_t buf[32]{};
                swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(val * 100.0f)));
                valStr = buf;
            }

            m_rt->DrawTextW(c.label.c_str(), static_cast<UINT32>(c.label.size()),
                            m_fmtLabel.Get(), lblRc, enabled ? brTextPri.Get() : brTextDim.Get());
            m_rt->DrawTextW(valStr.c_str(), static_cast<UINT32>(valStr.size()),
                            m_fmtValue.Get(), valRc, enabled ? brTextSec.Get() : brTextDim.Get());

            m_rt->FillRoundedRectangle(D2D1::RoundedRect(hb.trackRect, 2.0f, 2.0f), brTrackBg.Get());

            if (c.hasCenterDetent) {
                float midX = 0.5f * (hb.trackRect.left + hb.trackRect.right);
                m_rt->DrawLine(D2D1::Point2F(midX, hb.trackRect.top - 3.5f),
                               D2D1::Point2F(midX, hb.trackRect.bottom + 3.5f), brTick.Get(), 1.2f);
            }

            float thumbX = hb.trackRect.left + val * (hb.trackRect.right - hb.trackRect.left);
            if (thumbX > hb.trackRect.left + 1.0f) {
                D2D1_RECT_F fillRc = D2D1::RectF(hb.trackRect.left, hb.trackRect.top, thumbX, hb.trackRect.bottom);
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(fillRc, 2.0f, 2.0f),
                                           enabled ? brAccent.Get() : brTextDim.Get());
            }

            float thumbY = 0.5f * (hb.trackRect.top + hb.trackRect.bottom);
            bool active  = (m_activeSliderHitIdx == hi);
            bool hovered = (m_hoverControlHitIdx == hi) && enabled;
            D2D1_ELLIPSE outer = D2D1::Ellipse(D2D1::Point2F(thumbX, thumbY), 8.5f, 8.5f);
            m_rt->FillEllipse(outer, brThumbOuter.Get());
            m_rt->DrawEllipse(outer, brThumbBorder.Get(), 1.0f);

            float innerR = active ? 4.2f : (hovered ? 6.0f : 5.0f);
            m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, thumbY), innerR, innerR),
                              enabled ? (hovered ? brAccentHov.Get() : brAccent.Get()) : brTextDim.Get());
        } else if (c.type == ControlType::Toggle) {
            bool on = m_params.GetBool(c.key, c.defaultVal >= 0.5f);
            bool hovered = (m_hoverControlHitIdx == hi);
            const bool hasSub = !c.onSubtitle.empty() || !c.offSubtitle.empty();

            D2D1_RECT_F lblRc = D2D1::RectF(hb.hitRect.left, hb.hitRect.top,
                                            hb.trackRect.left - 8.0f,
                                            hasSub ? (hb.hitRect.top + 19.0f) : hb.hitRect.bottom);
            m_rt->DrawTextW(c.label.c_str(), static_cast<UINT32>(c.label.size()),
                            m_fmtLabel.Get(), lblRc, brTextPri.Get());

            if (hasSub) {
                const std::wstring& sub = on
                    ? ((c.isAudioToggle && m_audioAutoMuted && !c.autoMutedSubtitle.empty()) ? c.autoMutedSubtitle : c.onSubtitle)
                    : c.offSubtitle;
                D2D1_RECT_F subRc = D2D1::RectF(hb.hitRect.left, hb.hitRect.top + 19.0f,
                                                hb.trackRect.left - 8.0f, hb.hitRect.bottom);
                m_rt->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()),
                                m_fmtCaption.Get(), subRc, brTextDim.Get());
            }

            D2D1_ROUNDED_RECT swRR = D2D1::RoundedRect(hb.trackRect, 10.0f, 10.0f);
            if (on) {
                m_rt->FillRoundedRectangle(swRR, hovered ? brAccentHov.Get() : brAccent.Get());
            } else {
                m_rt->FillRoundedRectangle(swRR, hovered ? brBtnHover.Get() : brBtnFill.Get());
                m_rt->DrawRoundedRectangle(swRR, brTrackBg.Get(), 1.2f);
            }
            float knobX = on ? (hb.trackRect.right - 10.0f) : (hb.trackRect.left + 10.0f);
            float knobY = 0.5f * (hb.trackRect.top + hb.trackRect.bottom);
            m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, knobY), 6.2f, 6.2f), brKnob.Get());
        } else if (c.type == ControlType::ActionButton) {
            bool hovered = (m_hoverControlHitIdx == hi);
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(hb.hitRect, 6.0f, 6.0f);
            m_rt->FillRoundedRectangle(rr, hovered ? brBtnHover.Get() : brBtnFill.Get());
            m_rt->DrawRoundedRectangle(rr, brCardBorder.Get(), 1.0f);
            m_rt->DrawTextW(c.label.c_str(), static_cast<UINT32>(c.label.size()),
                            m_fmtBtn.Get(), hb.hitRect, brTextPri.Get());
        }
    }

    if (!m_desc.interactionHint.empty() && m_hintRect.bottom > m_hintRect.top) {
        m_rt->DrawTextW(m_desc.interactionHint.c_str(),
                        static_cast<UINT32>(m_desc.interactionHint.size()),
                        m_fmtCaption.Get(), m_hintRect, brTextDim.Get());
    }

    // Bottom full-width Stop / Resume Wallpaper Fluent button
    {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(m_stopBtn, 7.0f, 7.0f);
        ComPtr<ID2D1SolidColorBrush> brStopBorder, brStopFg;

        if (m_isStopped) {
            m_rt->FillRoundedRectangle(rr, m_hoverStopBtn ? brAccentHov.Get() : brAccent.Get());
            m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f), &brStopBorder);
            m_rt->DrawRoundedRectangle(rr, brStopBorder.Get(), 1.0f);

            float accentLuma = 0.2126f * SrgbToLinear(m_accent.r)
                             + 0.7152f * SrgbToLinear(m_accent.g)
                             + 0.0722f * SrgbToLinear(m_accent.b);
            D2D1_COLOR_F fgCol = (accentLuma >= 0.34f)
                ? D2D1::ColorF(0.05f, 0.07f, 0.10f, 1.0f)
                : D2D1::ColorF(0.98f, 0.99f, 1.00f, 1.0f);
            m_rt->CreateSolidColorBrush(fgCol, &brStopFg);
        } else {
            m_rt->FillRoundedRectangle(rr, m_hoverStopBtn ? brBtnHover.Get() : brBtnFill.Get());
            m_rt->CreateSolidColorBrush(
                D2D1::ColorF(1.0f, 1.0f, 1.0f, m_hoverStopBtn ? 0.18f : 0.11f), &brStopBorder);
            m_rt->DrawRoundedRectangle(rr, brStopBorder.Get(), 1.0f);
            brStopFg = brTextPri;
        }

        const wchar_t* label = m_isStopped ? L"Resume Wallpaper" : L"Stop Wallpaper";
        const UINT32 labelLen = static_cast<UINT32>(wcslen(label));
        const float btnW = m_stopBtn.right - m_stopBtn.left;
        const float btnH = m_stopBtn.bottom - m_stopBtn.top;

        ComPtr<IDWriteTextLayout> layout;
        if (m_dwriteFactory && m_fmtBtn &&
            SUCCEEDED(m_dwriteFactory->CreateTextLayout(label, labelLen, m_fmtBtn.Get(), btnW, btnH, &layout)) &&
            layout) {
            layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            DWRITE_TEXT_METRICS tm{};
            layout->GetMetrics(&tm);

            const float iconW = 8.5f;
            const float gap = 7.5f;
            const float totalW = iconW + gap + tm.width;
            const float startX = m_stopBtn.left + 0.5f * (btnW - totalW);
            const float cy = 0.5f * (m_stopBtn.top + m_stopBtn.bottom);

            if (m_isStopped) {
                ComPtr<ID2D1PathGeometry> tri;
                if (m_d2dFactory && SUCCEEDED(m_d2dFactory->CreatePathGeometry(&tri)) && tri) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(tri->Open(&sink)) && sink) {
                        sink->BeginFigure(D2D1::Point2F(startX + 1.0f, cy - 4.6f), D2D1_FIGURE_BEGIN_FILLED);
                        sink->AddLine(D2D1::Point2F(startX + iconW, cy));
                        sink->AddLine(D2D1::Point2F(startX + 1.0f, cy + 4.6f));
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        m_rt->FillGeometry(tri.Get(), brStopFg.Get());
                    }
                }
            } else {
                D2D1_RECT_F sq = D2D1::RectF(startX, cy - 4.0f, startX + 8.0f, cy + 4.0f);
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(sq, 1.6f, 1.6f), brStopFg.Get());
            }

            m_rt->DrawTextLayout(D2D1::Point2F(startX + iconW + gap, m_stopBtn.top),
                                 layout.Get(), brStopFg.Get());
        } else {
            m_rt->DrawTextW(label, labelLen, m_fmtBtn.Get(), m_stopBtn, brStopFg.Get());
        }
    }

    HRESULT hr = m_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) DiscardRenderTarget();
}

LRESULT CALLBACK TrayFlyout::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TrayFlyout* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TrayFlyout*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<TrayFlyout*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleMessage(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT TrayFlyout::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(m_hwnd, &ps);
        Render();
        EndPaint(m_hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        float x = static_cast<short>(LOWORD(lParam)) / m_dpiScale;
        float y = static_cast<short>(HIWORD(lParam)) / m_dpiScale;

        if (HitRect(m_resetBtn, x, y)) {
            if (m_onReset) m_onReset();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }

        if (HitRect(m_stopBtn, x, y)) {
            if (m_onToggleStop) m_onToggleStop();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }

        for (size_t i = 0; i < m_switcher.size() && i < m_switcherPills.size(); ++i) {
            if (m_switcher[i].available && HitRect(m_switcherPills[i], x, y)) {
                if ((m_switcher[i].id != m_desc.id || m_isStopped) && m_onSwitchScene) {
                    m_onSwitchScene(m_switcher[i].id);
                }
                return 0;
            }
        }

        for (int hi = 0; hi < static_cast<int>(m_hitBoxes.size()); ++hi) {
            const auto& hb = m_hitBoxes[hi];
            const auto& c = m_desc.controls[hb.controlIdx];
            if (!HitRect(hb.hitRect, x, y)) continue;

            if (c.type == ControlType::PillGroup) {
                for (int k = 0; k < static_cast<int>(hb.pillRects.size()); ++k) {
                    if (HitRect(hb.pillRects[k], x, y)) {
                        m_params.Set(c.key, static_cast<float>(k));
                        if (m_onParamsChange) m_onParamsChange(m_params, true);
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                        return 0;
                    }
                }
            } else if (c.type == ControlType::Toggle) {
                bool on = m_params.GetBool(c.key, c.defaultVal >= 0.5f);
                m_params.Set(c.key, on ? 0.0f : 1.0f);
                if (m_onParamsChange) m_onParamsChange(m_params, true);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            } else if (c.type == ControlType::ActionButton) {
                if (m_onAction) m_onAction(c.key);
                return 0;
            } else if (c.type == ControlType::Slider && IsControlEnabled(c)) {
                m_activeSliderHitIdx = hi;
                SetCapture(m_hwnd);
                UpdateSliderFromDipX(hi, x);
                return 0;
            }
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        float x = static_cast<short>(LOWORD(lParam)) / m_dpiScale;
        float y = static_cast<short>(HIWORD(lParam)) / m_dpiScale;
        if (m_activeSliderHitIdx >= 0) {
            UpdateSliderFromDipX(m_activeSliderHitIdx, x);
        } else {
            bool hr = HitRect(m_resetBtn, x, y);
            bool hStop = HitRect(m_stopBtn, x, y);
            int hSw = -1;
            for (size_t i = 0; i < m_switcherPills.size(); ++i) {
                if (HitRect(m_switcherPills[i], x, y)) { hSw = static_cast<int>(i); break; }
            }
            int hCtl = -1, hSub = -1;
            for (int hi = 0; hi < static_cast<int>(m_hitBoxes.size()); ++hi) {
                if (HitRect(m_hitBoxes[hi].hitRect, x, y)) {
                    hCtl = hi;
                    if (m_hitBoxes[hi].type == ControlType::PillGroup) {
                        for (int k = 0; k < static_cast<int>(m_hitBoxes[hi].pillRects.size()); ++k) {
                            if (HitRect(m_hitBoxes[hi].pillRects[k], x, y)) { hSub = k; break; }
                        }
                    }
                    break;
                }
            }
            if (hr != m_hoverResetBtn || hStop != m_hoverStopBtn || hSw != m_hoverSwitcherIdx ||
                hCtl != m_hoverControlHitIdx || hSub != m_hoverSubPillIdx) {
                m_hoverResetBtn = hr;
                m_hoverStopBtn = hStop;
                m_hoverSwitcherIdx = hSw;
                m_hoverControlHitIdx = hCtl;
                m_hoverSubPillIdx = hSub;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (m_activeSliderHitIdx >= 0) {
            m_activeSliderHitIdx = -1;
            ReleaseCapture();
            if (m_onParamsChange) m_onParamsChange(m_params, true);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { Hide(); return 0; }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) Hide();
        return 0;
    case WM_DPICHANGED:
        ComputeLayout();
        DiscardRenderTarget();
        ResizeWindowToFit(true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

} // namespace suite

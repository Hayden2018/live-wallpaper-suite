#pragma once

// core/desktop_input.h
// Unified WH_MOUSE_LL + Windows MSAA icon-priority desktop input router for
// LiveWallpaperSuite. Supports:
//   - Swallowed object dragging (Sun, Black Hole, Moon, Lily Pads) with ZERO
//     VK_LBUTTON trap and stale-drag clearing on fresh L/R button down
//   - Non-blocking bare-desktop single-click & double-click
//   - Optional bare-desktop hover tracking (Koi Pond wake)
//   - Optional bare-desktop mouse wheel zoom (Solar System & Black Hole, ignoring Ctrl+Scroll)
// Leaves desktop icons and Explorer's empty-space marquee box 100% native!

#include "core/wallpaper_scene.h"

#include <windows.h>

#include <atomic>
#include <deque>
#include <functional>
#include <mutex>

namespace suite {

constexpr UINT WM_SUITE_DESKTOP_INPUT = WM_APP + 20;

class DesktopInputHook {
public:
    using HitTestFn = std::function<bool(float u, float v, int screenW, int screenH)>;

    bool Install(HWND notifyHwnd, HWND renderHwnd);
    void Uninstall();

    void SetRenderHwnd(HWND renderHwnd);
    void SetEnabled(bool enabled);

    // Called whenever the active scene changes or shuts down (thread-safe!)
    void SetSceneHooks(HitTestFn hitTestDrag, bool wantsWheel, bool wantsHover);

    // Drains queued DesktopInputEvents on the UI thread in response to WM_SUITE_DESKTOP_INPUT
    void DrainEvents(std::vector<DesktopInputEvent>& outEvents);

private:
    static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);
    static bool IsDesktopIconAtPoint(POINT pt);
    bool IsPointOnBareDesktop(POINT pt, bool checkIcons, float& outU, float& outV,
                              int& outW, int& outH) const;
    void PushEvent(const DesktopInputEvent& ev);

    HHOOK m_hook = nullptr;
    HWND m_notifyHwnd = nullptr;
    HWND m_renderHwnd = nullptr;
    std::atomic<bool> m_enabled{true};

    mutable std::mutex m_hookCbMutex;
    HitTestFn m_hitTestDrag;
    bool m_wantsWheel = false;
    bool m_wantsHover = false;

    bool m_dragging = false;
    POINT m_lastDragPt{0, 0};
    ULONGLONG m_lastClickMs = 0;
    POINT m_lastClickPt{0, 0};
    ULONGLONG m_lastHoverMs = 0;

    std::mutex m_queueMutex;
    std::deque<DesktopInputEvent> m_queue;
};

} // namespace suite

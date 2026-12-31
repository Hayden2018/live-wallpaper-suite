// core/desktop_input.cpp
// Unified WH_MOUSE_LL + MSAA icon-priority desktop input router.

#include "core/desktop_input.h"

#include <oleacc.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <string>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

DesktopInputHook* g_inputHook = nullptr;

std::wstring GetWndClass(HWND h) {
    if (!h) return L"";
    wchar_t buf[128]{};
    int len = GetClassNameW(h, buf, 128);
    return len > 0 ? std::wstring(buf, len) : L"";
}

} // namespace

bool DesktopInputHook::Install(HWND notifyHwnd, HWND renderHwnd) {
    Uninstall();
    m_notifyHwnd = notifyHwnd;
    m_renderHwnd = renderHwnd;
    m_dragging = false;
    g_inputHook = this;
    m_hook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, GetModuleHandleW(nullptr), 0);
    return m_hook != nullptr;
}

void DesktopInputHook::Uninstall() {
    if (m_hook) {
        UnhookWindowsHookEx(m_hook);
        m_hook = nullptr;
    }
    m_dragging = false;
    if (g_inputHook == this) g_inputHook = nullptr;
}

void DesktopInputHook::SetRenderHwnd(HWND renderHwnd) {
    m_renderHwnd = renderHwnd;
}

void DesktopInputHook::SetEnabled(bool enabled) {
    m_enabled.store(enabled, std::memory_order_relaxed);
    if (!enabled) m_dragging = false;
}

void DesktopInputHook::SetSceneHooks(HitTestFn hitTestDrag, bool wantsWheel, bool wantsHover) {
    std::lock_guard<std::mutex> lock(m_hookCbMutex);
    m_hitTestDrag = std::move(hitTestDrag);
    m_wantsWheel = wantsWheel;
    m_wantsHover = wantsHover;
    m_dragging = false;
}

void DesktopInputHook::PushEvent(const DesktopInputEvent& ev) {
    bool shouldPost = true;
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        // Coalesce consecutive DragMove events (prevents 1000 Hz mouse-move queue flooding
        // while preserving exact cumulative dx/dy deltas and latest cursor UV).
        if (ev.type == DesktopInputType::DragMove && !m_queue.empty() &&
            m_queue.back().type == DesktopInputType::DragMove) {
            auto& back = m_queue.back();
            back.u = ev.u;
            back.v = ev.v;
            back.dxPx += ev.dxPx;
            back.dyPx += ev.dyPx;
            back.screenW = ev.screenW;
            back.screenH = ev.screenH;
            shouldPost = false;
        } else {
            if (m_queue.size() >= 128) m_queue.pop_front();
            m_queue.push_back(ev);
        }
    }
    if (shouldPost && m_notifyHwnd) {
        PostMessageW(m_notifyHwnd, WM_SUITE_DESKTOP_INPUT, 0, 0);
    }
}

void DesktopInputHook::DrainEvents(std::vector<DesktopInputEvent>& outEvents) {
    outEvents.clear();
    std::lock_guard<std::mutex> lock(m_queueMutex);
    outEvents.reserve(m_queue.size());
    while (!m_queue.empty()) {
        outEvents.push_back(m_queue.front());
        m_queue.pop_front();
    }
}

bool DesktopInputHook::IsDesktopIconAtPoint(POINT pt) {
    ComPtr<IAccessible> acc;
    VARIANT varChild{};
    VariantInit(&varChild);

    HRESULT hr = AccessibleObjectFromPoint(pt, &acc, &varChild);
    if (FAILED(hr) || !acc) {
        VariantClear(&varChild);
        return false;
    }

    bool isIcon = false;
    if (varChild.vt == VT_I4 && varChild.lVal != CHILDID_SELF) {
        isIcon = true;
    } else {
        VARIANT varRole{};
        VariantInit(&varRole);
        if (SUCCEEDED(acc->get_accRole(varChild, &varRole))) {
            if (varRole.vt == VT_I4 &&
                (varRole.lVal == ROLE_SYSTEM_LISTITEM || varRole.lVal == ROLE_SYSTEM_GRAPHIC)) {
                isIcon = true;
            }
        }
        VariantClear(&varRole);
    }

    VariantClear(&varChild);
    return isIcon;
}

bool DesktopInputHook::IsPointOnBareDesktop(POINT pt, bool checkIcons, float& outU, float& outV,
                                            int& outW, int& outH) const {
    HWND under = WindowFromPoint(pt);
    if (!under) return false;

    bool isDesktopSurface = false;
    if (under == m_renderHwnd) {
        isDesktopSurface = true;
    } else {
        std::wstring cls = GetWndClass(under);
        if (cls == L"SysListView32") {
            std::wstring pcls = GetWndClass(GetParent(under));
            isDesktopSurface = (pcls == L"SHELLDLL_DefView");
        } else if (cls == L"SHELLDLL_DefView" || cls == L"Progman" || cls == L"WorkerW") {
            isDesktopSurface = true;
        }
    }
    if (!isDesktopSurface) return false;

    if (checkIcons && IsDesktopIconAtPoint(pt)) {
        return false;
    }

    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) return false;

    outU = static_cast<float>(pt.x - vx) / static_cast<float>(vw);
    outV = static_cast<float>(pt.y - vy) / static_cast<float>(vh);
    outW = vw;
    outH = vh;
    return true;
}

LRESULT CALLBACK DesktopInputHook::LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_inputHook && g_inputHook->m_enabled.load(std::memory_order_relaxed) &&
        g_inputHook->m_notifyHwnd) {
        auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        if (ms && !(ms->flags & LLMHF_INJECTED)) {
            if (wParam == WM_LBUTTONDOWN) {
                // Safely clear any stale swallowed drag if WM_LBUTTONUP was lost over an elevated window
                if (g_inputHook->m_dragging) {
                    g_inputHook->m_dragging = false;
                    DesktopInputEvent endEv{};
                    endEv.type = DesktopInputType::DragEnd;
                    g_inputHook->PushEvent(endEv);
                }

                float u = 0.5f, v = 0.5f;
                int vw = 1920, vh = 1080;
                if (g_inputHook->IsPointOnBareDesktop(ms->pt, true, u, v, vw, vh)) {
                    bool hitDrag = false;
                    {
                        std::lock_guard<std::mutex> lock(g_inputHook->m_hookCbMutex);
                        if (g_inputHook->m_hitTestDrag) {
                            hitDrag = g_inputHook->m_hitTestDrag(u, v, vw, vh);
                        }
                    }

                    if (hitDrag) {
                        g_inputHook->m_dragging = true;
                        g_inputHook->m_lastDragPt = ms->pt;
                        DesktopInputEvent ev{};
                        ev.type = DesktopInputType::DragStart;
                        ev.u = u; ev.v = v; ev.screenW = vw; ev.screenH = vh;
                        g_inputHook->PushEvent(ev);
                        // Swallow strictly object drags so Explorer does NOT draw a marquee!
                        return 1;
                    }

                    // Non-blocking bare-desktop click & double-click detection
                    ULONGLONG nowMs = GetTickCount64();
                    UINT dblMs = GetDoubleClickTime();
                    int maxDx = std::max(4, GetSystemMetrics(SM_CXDOUBLECLK));
                    int maxDy = std::max(4, GetSystemMetrics(SM_CYDOUBLECLK));
                    bool isDouble = (nowMs - g_inputHook->m_lastClickMs <= dblMs) &&
                                    (std::abs(ms->pt.x - g_inputHook->m_lastClickPt.x) <= maxDx) &&
                                    (std::abs(ms->pt.y - g_inputHook->m_lastClickPt.y) <= maxDy);

                    DesktopInputEvent ev{};
                    ev.u = u; ev.v = v; ev.screenW = vw; ev.screenH = vh;
                    if (isDouble) {
                        ev.type = DesktopInputType::DoubleClick;
                        g_inputHook->m_lastClickMs = 0;
                    } else {
                        ev.type = DesktopInputType::Click;
                        g_inputHook->m_lastClickMs = nowMs;
                        g_inputHook->m_lastClickPt = ms->pt;
                    }
                    g_inputHook->PushEvent(ev);
                }
            } else if (wParam == WM_RBUTTONDOWN && g_inputHook->m_dragging) {
                g_inputHook->m_dragging = false;
                DesktopInputEvent endEv{};
                endEv.type = DesktopInputType::DragEnd;
                g_inputHook->PushEvent(endEv);
            } else if (wParam == WM_MOUSEMOVE) {
                if (g_inputHook->m_dragging) {
                    // NOTE: NEVER check GetAsyncKeyState(VK_LBUTTON) here — swallowing WM_LBUTTONDOWN
                    // with `return 1` prevents Windows from setting the VK_LBUTTON high bit!
                    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
                    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
                    const int vw = std::max(1, GetSystemMetrics(SM_CXVIRTUALSCREEN));
                    const int vh = std::max(1, GetSystemMetrics(SM_CYVIRTUALSCREEN));
                    DesktopInputEvent ev{};
                    ev.type = DesktopInputType::DragMove;
                    ev.u = static_cast<float>(ms->pt.x - vx) / static_cast<float>(vw);
                    ev.v = static_cast<float>(ms->pt.y - vy) / static_cast<float>(vh);
                    ev.dxPx = ms->pt.x - g_inputHook->m_lastDragPt.x;
                    ev.dyPx = ms->pt.y - g_inputHook->m_lastDragPt.y;
                    ev.screenW = vw;
                    ev.screenH = vh;
                    g_inputHook->m_lastDragPt = ms->pt;
                    g_inputHook->PushEvent(ev);
                } else {
                    bool wantsHover = false;
                    {
                        std::lock_guard<std::mutex> lock(g_inputHook->m_hookCbMutex);
                        wantsHover = g_inputHook->m_wantsHover;
                    }
                    if (wantsHover) {
                        ULONGLONG nowMs = GetTickCount64();
                        if (nowMs - g_inputHook->m_lastHoverMs >= 30) {
                            float u = 0.5f, v = 0.5f;
                            int vw = 1920, vh = 1080;
                            if (g_inputHook->IsPointOnBareDesktop(ms->pt, false, u, v, vw, vh)) {
                                g_inputHook->m_lastHoverMs = nowMs;
                                DesktopInputEvent ev{};
                                ev.type = DesktopInputType::HoverMove;
                                ev.u = u; ev.v = v; ev.screenW = vw; ev.screenH = vh;
                                g_inputHook->PushEvent(ev);
                            }
                        }
                    }
                }
            } else if (wParam == WM_LBUTTONUP && g_inputHook->m_dragging) {
                g_inputHook->m_dragging = false;
                const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
                const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
                const int vw = std::max(1, GetSystemMetrics(SM_CXVIRTUALSCREEN));
                const int vh = std::max(1, GetSystemMetrics(SM_CYVIRTUALSCREEN));
                DesktopInputEvent ev{};
                ev.type = DesktopInputType::DragEnd;
                ev.u = static_cast<float>(ms->pt.x - vx) / static_cast<float>(vw);
                ev.v = static_cast<float>(ms->pt.y - vy) / static_cast<float>(vh);
                ev.screenW = vw;
                ev.screenH = vh;
                g_inputHook->PushEvent(ev);
                return 1;
            } else if (wParam == WM_MOUSEWHEEL) {
                // Never hijack Ctrl+Scroll (Windows Explorer desktop icon resizing!)
                if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) == 0) {
                    bool wantsWheel = false;
                    {
                        std::lock_guard<std::mutex> lock(g_inputHook->m_hookCbMutex);
                        wantsWheel = g_inputHook->m_wantsWheel;
                    }
                    if (wantsWheel) {
                        float u = 0.5f, v = 0.5f;
                        int vw = 1920, vh = 1080;
                        if (g_inputHook->IsPointOnBareDesktop(ms->pt, false, u, v, vw, vh)) {
                            short delta = static_cast<short>(HIWORD(ms->mouseData));
                            DesktopInputEvent ev{};
                            ev.type = DesktopInputType::Wheel;
                            ev.u = u; ev.v = v;
                            ev.wheelDelta = delta;
                            ev.screenW = vw; ev.screenH = vh;
                            g_inputHook->PushEvent(ev);
                        }
                    }
                }
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

} // namespace suite

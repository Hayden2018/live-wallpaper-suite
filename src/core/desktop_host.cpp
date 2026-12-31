// core/desktop_host.cpp
// Implements Windows 10/11 desktop wallpaper hosting (Win11 24H2 Progman +
// classic WorkerW), occlusion detection, and cached taskbar geometry queries.

#include "core/desktop_host.h"

#include <dwmapi.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <mutex>

namespace suite {

namespace {

std::mutex g_logMutex;
std::wstring g_logPath;

std::wstring GetWndClassName(HWND h) {
    if (!h) return L"";
    wchar_t buf[128]{};
    int len = GetClassNameW(h, buf, 128);
    return len > 0 ? std::wstring(buf, len) : L"";
}

HWND FindShellDefView(HWND& outOwner) {
    outOwner = nullptr;
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (progman) {
        HWND defView = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr);
        if (defView) {
            outOwner = progman;
            return defView;
        }
    }

    struct EnumData {
        HWND defView = nullptr;
        HWND owner = nullptr;
    } data{};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* d = reinterpret_cast<EnumData*>(lp);
        HWND def = FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr);
        if (def) {
            d->defView = def;
            d->owner = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&data));

    outOwner = data.owner;
    return data.defView;
}

HWND FindClassicWorkerW(HWND progman) {
    HWND owner = nullptr;
    FindShellDefView(owner);
    if (!owner) return nullptr;
    if (owner == progman) {
        return FindWindowExW(nullptr, progman, L"WorkerW", nullptr);
    }
    return FindWindowExW(nullptr, owner, L"WorkerW", nullptr);
}

bool IsRaised24H2Progman(HWND progman, HWND shellView) {
    if (!progman || !shellView) return false;
    if (GetParent(shellView) != progman) return false;
    HWND workerChild = FindWindowExW(progman, nullptr, L"WorkerW", nullptr);
    return (workerChild != nullptr);
}

RECT GetVirtualScreenRect() {
    RECT r{};
    r.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    r.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    r.right = r.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    r.bottom = r.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return r;
}

RECT ComputeLocalBounds(HWND parent) {
    RECT virt = GetVirtualScreenRect();
    if (!parent) return virt;
    POINT tl{virt.left, virt.top};
    POINT br{virt.right, virt.bottom};
    ScreenToClient(parent, &tl);
    ScreenToClient(parent, &br);
    RECT local{tl.x, tl.y, br.x, br.y};
    if (local.right <= local.left || local.bottom <= local.top) {
        GetClientRect(parent, &local);
    }
    return local;
}

} // namespace

void Logger::Init(const std::wstring& logFilePath) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logPath = logFilePath;
    std::wofstream f(g_logPath, std::ios::trunc);
    if (f) f << L"=== LiveWallpaperSuite Log ===\n";
}

void Logger::Info(const std::wstring& msg) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t stamp[64]{};
    swprintf_s(stamp, L"[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    std::wstring line = std::wstring(stamp) + msg + L"\n";
    OutputDebugStringW(line.c_str());

    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!g_logPath.empty()) {
        std::wofstream f(g_logPath, std::ios::app);
        if (f) f << line;
    }
}

AttachResult AttachToDesktop(HWND wallpaperHwnd, AttachMode requestedMode, LayeredOption layeredOpt) {
    AttachResult res{};
    if (!wallpaperHwnd || !IsWindow(wallpaperHwnd)) return res;

    if (requestedMode == AttachMode::Windowed) {
        RECT r{};
        GetClientRect(wallpaperHwnd, &r);
        res.success = true;
        res.usedMode = AttachMode::Windowed;
        res.targetRect = r;
        ShowWindow(wallpaperHwnd, SW_SHOW);
        Logger::Info(L"Running in Windowed debug mode (not attached to desktop).");
        return res;
    }

    HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) {
        Logger::Info(L"AttachToDesktop failed: Progman not found.");
        return res;
    }

    DWORD_PTR smResult = 0;
    SendMessageTimeoutW(progman, 0x052C, 0x0000000D, 1, SMTO_NORMAL, 1000, &smResult);

    HWND shellOwner = nullptr;
    HWND shellView = FindShellDefView(shellOwner);
    bool is24H2 = IsRaised24H2Progman(progman, shellView);

    AttachMode chosen = requestedMode;
    if (chosen == AttachMode::Auto) {
        chosen = is24H2 ? AttachMode::Raised24H2 : AttachMode::ClassicWorkerW;
    }

    HWND parent = nullptr;
    bool needLayered = false;

    if (chosen == AttachMode::Raised24H2) {
        parent = progman;
        needLayered = (layeredOpt != LayeredOption::ForceOff);
    } else {
        parent = FindClassicWorkerW(progman);
        if (!parent) {
            SendMessageTimeoutW(progman, 0x052C, 0, 0, SMTO_NORMAL, 1000, &smResult);
            parent = FindClassicWorkerW(progman);
        }
        if (!parent) parent = progman;
        needLayered = (layeredOpt == LayeredOption::ForceOn);
    }

    LONG_PTR style = GetWindowLongPtrW(wallpaperHwnd, GWL_STYLE);
    style &= ~(WS_POPUP | WS_OVERLAPPEDWINDOW);
    style |= WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
    SetWindowLongPtrW(wallpaperHwnd, GWL_STYLE, style);

    LONG_PTR exStyle = GetWindowLongPtrW(wallpaperHwnd, GWL_EXSTYLE);
    exStyle |= WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT;
    if (needLayered) exStyle |= WS_EX_LAYERED;
    else exStyle &= ~WS_EX_LAYERED;
    SetWindowLongPtrW(wallpaperHwnd, GWL_EXSTYLE, exStyle);

    if (needLayered) {
        SetLayeredWindowAttributes(wallpaperHwnd, 0, 255, LWA_ALPHA);
    }

    SetParent(wallpaperHwnd, parent);
    RECT bounds = ComputeLocalBounds(parent);

    HWND insertAfter = HWND_BOTTOM;
    if (chosen == AttachMode::Raised24H2 && shellView && GetParent(shellView) == parent) {
        insertAfter = shellView;
    }

    SetWindowPos(wallpaperHwnd, insertAfter,
                 bounds.left, bounds.top,
                 bounds.right - bounds.left, bounds.bottom - bounds.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED);

    res.success = true;
    res.usedMode = chosen;
    res.hostParent = parent;
    res.shellView = shellView;
    res.progman = progman;
    res.targetRect = bounds;
    res.usedLayered = needLayered;

    Logger::Info(std::wstring(L"Attached to desktop via ") +
                 (chosen == AttachMode::Raised24H2 ? L"Raised24H2(Progman)" : L"ClassicWorkerW") +
                 L", size=" + std::to_wstring(bounds.right - bounds.left) + L"x" +
                 std::to_wstring(bounds.bottom - bounds.top));
    return res;
}

RECT SyncWallpaperBounds(HWND wallpaperHwnd, const AttachResult& attach) {
    if (attach.usedMode == AttachMode::Windowed) {
        RECT r{};
        GetClientRect(wallpaperHwnd, &r);
        return r;
    }
    RECT bounds = ComputeLocalBounds(attach.hostParent);
    HWND insertAfter = (attach.usedMode == AttachMode::Raised24H2 && attach.shellView &&
                        GetParent(attach.shellView) == attach.hostParent)
                       ? attach.shellView : HWND_BOTTOM;
    SetWindowPos(wallpaperHwnd, insertAfter,
                 bounds.left, bounds.top,
                 bounds.right - bounds.left, bounds.bottom - bounds.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return bounds;
}

bool IsDesktopAttachmentHealthy(HWND wallpaperHwnd, const AttachResult& attach) {
    if (attach.usedMode == AttachMode::Windowed) return IsWindow(wallpaperHwnd) != FALSE;
    if (!wallpaperHwnd || !IsWindow(wallpaperHwnd)) return false;
    if (!attach.hostParent || !IsWindow(attach.hostParent)) return false;
    if (GetParent(wallpaperHwnd) != attach.hostParent) return false;
    return true;
}

void NotifyDesktopAfterDetach(const AttachResult& attach) {
    if (attach.usedMode == AttachMode::Windowed) return;
    if (attach.progman && IsWindow(attach.progman)) {
        InvalidateRect(attach.progman, nullptr, TRUE);
    }
    if (attach.hostParent && IsWindow(attach.hostParent)) {
        InvalidateRect(attach.hostParent, nullptr, TRUE);
    }
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, nullptr, SPIF_SENDCHANGE);
}

bool IsDesktopOccluded(HWND wallpaperHwnd) {
    if (!wallpaperHwnd || !IsWindow(wallpaperHwnd)) return false;

    HMONITOR mon = MonitorFromWindow(wallpaperHwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return false;
    const RECT work = mi.rcWork;
    const int workW = work.right - work.left;
    const int workH = work.bottom - work.top;
    if (workW <= 0 || workH <= 0) return false;

    struct CheckCtx {
        HWND self;
        RECT work;
        bool occluded;
    } ctx{wallpaperHwnd, work, false};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<CheckCtx*>(lp);
        if (hwnd == c->self) return TRUE;
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
            return TRUE;
        }

        std::wstring cls = GetWndClassName(hwnd);
        if (cls == L"Progman" || cls == L"WorkerW" || cls == L"Shell_TrayWnd" ||
            cls == L"Shell_SecondaryTrayWnd" || cls == L"Windows.UI.Core.CoreWindow" ||
            cls == L"LiveWallpaperSuiteFluentFlyoutWnd") {
            return TRUE;
        }

        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (ex & WS_EX_TOOLWINDOW) return TRUE;

        RECT rc{};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
            if (!GetWindowRect(hwnd, &rc)) return TRUE;
        }

        if (rc.left <= c->work.left + 8 && rc.top <= c->work.top + 8 &&
            rc.right >= c->work.right - 8 && rc.bottom >= c->work.bottom - 8) {
            c->occluded = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return ctx.occluded;
}

TaskbarMetrics QueryPrimaryTaskbarMetrics() {
    TaskbarMetrics out{};
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return out;

    const float fullH = static_cast<float>(std::max<LONG>(1, mi.rcMonitor.bottom - mi.rcMonitor.top));
    const float bottomPx = static_cast<float>(std::max<LONG>(0, mi.rcMonitor.bottom - mi.rcWork.bottom));
    const float topPx    = static_cast<float>(std::max<LONG>(0, mi.rcWork.top - mi.rcMonitor.top));

    out.bottomFrac = std::clamp(bottomPx / fullH, 0.0f, 0.14f);
    out.signedOffsetNdc = std::clamp((bottomPx - topPx) / fullH, -0.14f, 0.14f);
    return out;
}

} // namespace suite

// main.cpp
// Entry point, resilient Win10/11 dual-window wallpaper host, unified tray menu,
// data-driven Fluent Acrylic flyout, and live scene switcher for LiveWallpaperSuite.

#include "core/d3d_utils.h"
#include "core/desktop_host.h"
#include "core/desktop_input.h"
#include "core/settings_store.h"
#include "core/suite_engine.h"
#include "core/tray_flyout.h"
#include "resource.h"
#include "scenes/scene_registry.h"

#include <powrprof.h>
#include <shellapi.h>
#include <wtsapi32.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cwctype>
#include <string>
#include <unordered_map>
#include <vector>

using namespace suite;

namespace {

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT_PTR TIMER_DEBOUNCE_RESIZE = 1;
constexpr UINT_PTR TIMER_REATTACH_RETRY  = 2;
constexpr UINT_PTR TIMER_MENU_RENDER     = 3;

constexpr UINT ID_TRAY_STATUS       = 1000;
constexpr UINT ID_TRAY_CONTROLS     = 1001;
constexpr UINT ID_TRAY_SCENE_BASE   = 1100; // 1100..1107 for all 8 scenes
constexpr UINT ID_TRAY_PAUSE        = 1015;
constexpr UINT ID_TRAY_FPS_24       = 1020;
constexpr UINT ID_TRAY_FPS_30       = 1021;
constexpr UINT ID_TRAY_FPS_60       = 1022;
constexpr UINT ID_TRAY_AUTOSTART    = 1030;
constexpr UINT ID_TRAY_REATTACH     = 1040;
constexpr UINT ID_TRAY_RELOAD       = 1041;
constexpr UINT ID_TRAY_EXIT         = 1099;

constexpr wchar_t AUTOSTART_REG_PATH[]   = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t AUTOSTART_VALUE_NAME[] = L"LiveWallpaperSuite";

struct PreviewJob {
    bool enabled = false;
    uint32_t width = 1920;
    uint32_t height = 1080;
    float timeSec = 4.0f;
    std::wstring outPath;
};

struct AppConfig {
    AttachMode mode = AttachMode::Auto;
    LayeredOption layered = LayeredOption::Auto;
    PresentMode present = PresentMode::HwndFlip;
    SceneId activeScene = SceneId::LakesideCampfire;
    bool sceneOverridden = false;
    int targetFps = 60;
    bool fpsOverridden = false;
    int durationSec = 0;
    float renderScale = 1.0f;
    bool occlusionPause = true;
    bool soundForceOff = false;
    bool enableLogFile = false;
    bool testSwitchAll = false;
    bool benchAllGpu = false;
    bool benchSingleScene = false;
    SceneId benchSceneId = SceneId::LakesideCampfire;
    PreviewJob preview;
    std::vector<std::wstring> extraArgs;
};

struct AppState {
    AppConfig config;
    HINSTANCE hInstance = nullptr;
    HWND controllerHwnd = nullptr;
    HWND renderHwnd = nullptr;
    HANDLE frameTimer = nullptr;
    UINT taskbarCreatedMsg = 0;
    NOTIFYICONDATAW nid{};
    HICON trayIcon = nullptr;
    HPOWERNOTIFY powerNotify = nullptr;
    bool trayAdded = false;

    AttachResult attach{};
    SuiteEngine engine;
    TrayFlyout flyout;
    DesktopInputHook desktopInput;

    SceneParams activeParams{};

    std::wstring exePath;
    std::wstring exeDir;
    std::wstring iniPath;

    bool userPaused = false;
    bool sessionLocked = false;
    bool displayOff = false;
    bool occluded = false;
    bool running = true;
    bool pendingResize = false;
    bool recreatingRenderWnd = false;
    bool recoveryPending = false;

    // Windowed-mode input mirroring state
    bool windowedDragging = false;
    POINT windowedLastDragPt{0, 0};
    ULONGLONG windowedLastClickMs = 0;
    POINT windowedLastClickPt{0, 0};

    std::chrono::steady_clock::time_point startTime;
    std::chrono::steady_clock::time_point lastFrameTime;
    std::chrono::steady_clock::time_point lastOcclusionCheck;
    std::chrono::steady_clock::time_point lastHealthCheck;
};

AppState* g_app = nullptr;

std::wstring GetExePath() {
    wchar_t path[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    return std::wstring(path, len);
}

std::wstring GetParentDir(const std::wstring& fullPath) {
    size_t slash = fullPath.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? fullPath.substr(0, slash) : L".";
}

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return s;
}

void ArmWaitTimer(HANDLE timer, int milliseconds) {
    if (!timer) return;
    LARGE_INTEGER due{};
    due.QuadPart = -static_cast<LONGLONG>(milliseconds) * 10000LL;
    SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
}

bool IsAudioSystemPaused(const AppState& app) {
    return app.userPaused || app.sessionLocked || app.displayOff || app.occluded;
}

void SyncAudioPauseState(AppState& app) {
    bool sysPaused = IsAudioSystemPaused(app);
    if (auto* sc = app.engine.ActiveScene()) {
        sc->SetAudioSystemPaused(sysPaused);
    }
    app.desktopInput.SetEnabled(!sysPaused && !app.recoveryPending);
}

void BindDesktopInputToActiveScene(AppState& app) {
    auto* sc = app.engine.ActiveScene();
    if (!sc) {
        app.desktopInput.SetSceneHooks(nullptr, false, false);
        return;
    }
    app.desktopInput.SetSceneHooks(
        [&app](float u, float v, int sw, int sh) {
            return app.engine.HitTestSwallowDrag(u, v, sw, sh);
        },
        sc->WantsWheel(),
        sc->WantsHover());
    app.desktopInput.SetEnabled(!IsAudioSystemPaused(app) && !app.recoveryPending);
}

void ForceDesktopRepaint(const AttachResult& attach) {
    if (attach.usedMode == AttachMode::Windowed) return;
    if (attach.hostParent && IsWindow(attach.hostParent)) {
        RedrawWindow(attach.hostParent, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
    if (attach.progman && IsWindow(attach.progman) && attach.progman != attach.hostParent) {
        RedrawWindow(attach.progman, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
}

void SetWallpaperStopped(AppState& app, bool stopped, bool renderBeforeShow = false) {
    app.userPaused = stopped;
    SyncAudioPauseState(app);
    app.flyout.SetStoppedState(stopped);

    if (stopped) {
        if (app.renderHwnd && IsWindow(app.renderHwnd)) {
            ShowWindow(app.renderHwnd, SW_HIDE);
            ForceDesktopRepaint(app.attach);
        }
        std::vector<DesktopInputEvent> discard;
        app.desktopInput.DrainEvents(discard);
        ArmWaitTimer(app.frameTimer, 500);
    } else {
        auto now = std::chrono::steady_clock::now();
        app.lastFrameTime = now;
        if (renderBeforeShow && app.renderHwnd && IsWindow(app.renderHwnd) && !app.recoveryPending) {
            float elapsed = std::chrono::duration<float>(now - app.startTime).count();
            app.engine.RenderFrame(0.016f, elapsed);
        }
        if (app.renderHwnd && IsWindow(app.renderHwnd)) {
            ShowWindow(app.renderHwnd,
                       (app.config.mode == AttachMode::Windowed) ? SW_SHOW : SW_SHOWNOACTIVATE);
            if (app.config.mode != AttachMode::Windowed) {
                SyncWallpaperBounds(app.renderHwnd, app.attach);
            }
        }
        ArmWaitTimer(app.frameTimer, 1);
    }
}

bool SwitchToScene(AppState& app, SceneId newId, bool saveGeneral) {
    if (!IsSceneAvailable(newId)) return false;

    const bool wasStopped = app.userPaused;
    if (wasStopped && newId == app.config.activeScene && app.engine.ActiveScene() != nullptr) {
        SetWallpaperStopped(app, false, false);
        return true;
    }

    // Detach hook callbacks BEFORE destroying old scene so WH_MOUSE_LL never touches dangling pointer!
    app.desktopInput.SetSceneHooks(nullptr, false, false);

    // Load per-scene settings from INI (defaults if first time)
    auto probe = CreateSceneById(newId);
    if (!probe) return false;
    SceneParams loaded = LoadSceneParams(app.iniPath, probe->Descriptor());
    probe.reset();

    // Selecting any wallpaper while stopped auto-resumes!
    if (wasStopped) {
        app.userPaused = false;
    }

    if (!app.engine.SwitchScene(newId, loaded, IsAudioSystemPaused(app))) {
        if (wasStopped) app.userPaused = true;
        return false;
    }

    app.config.activeScene = newId;
    app.activeParams = loaded;
    if (app.config.soundForceOff && app.engine.ActiveScene()) {
        for (const auto& c : app.engine.ActiveScene()->Descriptor().controls) {
            if (c.isAudioToggle) app.activeParams.Set(c.key, 0.0f);
        }
    }

    BindDesktopInputToActiveScene(app);
    if (auto* sc = app.engine.ActiveScene()) {
        app.flyout.SetActiveScene(sc->Descriptor(), app.activeParams, sc->IsAudioAutoMuted());
    }

    if (saveGeneral) {
        SaveGeneralSettings(app.iniPath, {app.config.activeScene, app.config.targetFps});
    }

    if (wasStopped) {
        SetWallpaperStopped(app, false, true);
    } else {
        ArmWaitTimer(app.frameTimer, 1);
    }
    return true;
}

HICON LoadAppIcon(HINSTANCE hInstance, bool smallIcon) {
    int cx = GetSystemMetrics(smallIcon ? SM_CXSMICON : SM_CXICON);
    int cy = GetSystemMetrics(smallIcon ? SM_CYSMICON : SM_CYICON);
    HICON icon = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR));
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

bool IsAutoStartEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUTOSTART_REG_PATH, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0, size = 0;
    bool exists = (RegQueryValueExW(key, AUTOSTART_VALUE_NAME, nullptr, &type, nullptr, &size) == ERROR_SUCCESS);
    RegCloseKey(key);
    return exists;
}

void SetAutoStartEnabled(bool enable, const std::wstring& exePath) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUTOSTART_REG_PATH, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return;
    if (enable) {
        std::wstring cmd = L"\"" + exePath + L"\"";
        RegSetValueExW(key, AUTOSTART_VALUE_NAME, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(cmd.c_str()),
                       static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, AUTOSTART_VALUE_NAME);
    }
    RegCloseKey(key);
}

AppConfig ParseCommandLine() {
    AppConfig cfg;
    cfg.activeScene = GetDefaultAvailableSceneId();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return cfg;

    for (int i = 1; i < argc; ++i) {
        std::wstring raw = argv[i];
        std::wstring arg = ToLower(raw);
        if (arg == L"--windowed" || arg == L"--mode=windowed") cfg.mode = AttachMode::Windowed;
        else if (arg == L"--mode=raised")  cfg.mode = AttachMode::Raised24H2;
        else if (arg == L"--mode=classic") cfg.mode = AttachMode::ClassicWorkerW;
        else if (arg == L"--mode=auto")    cfg.mode = AttachMode::Auto;
        else if (arg == L"--layered=on")   cfg.layered = LayeredOption::ForceOn;
        else if (arg == L"--layered=off")  cfg.layered = LayeredOption::ForceOff;
        else if (arg == L"--present=hwnd")   cfg.present = PresentMode::HwndFlip;
        else if (arg == L"--present=dcomp")  cfg.present = PresentMode::DComp;
        else if (arg == L"--present=bitblt") cfg.present = PresentMode::HwndBitBlt;
        else if (arg == L"--no-occlusion-pause") cfg.occlusionPause = false;
        else if (arg == L"--sound=off") cfg.soundForceOff = true;
        else if (arg == L"--log") cfg.enableLogFile = true;
        else if (arg == L"--test-switch-all") cfg.testSwitchAll = true;
        else if (arg == L"--bench-all-gpu") cfg.benchAllGpu = true;
        else if (arg.rfind(L"--bench-scene=", 0) == 0) {
            std::string sk = WideToUtf8(arg.substr(14));
            SceneId parsed = cfg.activeScene;
            if (ParseSceneIdKey(sk, parsed)) {
                cfg.benchAllGpu = true;
                cfg.benchSingleScene = true;
                cfg.benchSceneId = parsed;
            }
        }
        else if (arg.rfind(L"--scene=", 0) == 0) {
            std::string sk = WideToUtf8(arg.substr(8));
            SceneId parsed = cfg.activeScene;
            if (ParseSceneIdKey(sk, parsed)) {
                cfg.activeScene = parsed;
                cfg.sceneOverridden = true;
            }
        } else if (arg.rfind(L"--fps=", 0) == 0) {
            int v = _wtoi(arg.substr(6).c_str());
            if (v >= 1 && v <= 120) { cfg.targetFps = v; cfg.fpsOverridden = true; }
        } else if (arg.rfind(L"--scale=", 0) == 0) {
            float v = static_cast<float>(_wtof(arg.substr(8).c_str()));
            if (v >= 0.25f && v <= 1.0f) cfg.renderScale = v;
        } else if (arg.rfind(L"--duration=", 0) == 0) {
            int v = _wtoi(arg.substr(11).c_str());
            if (v > 0) cfg.durationSec = v;
        } else if (arg.rfind(L"--render-preview=", 0) == 0) {
            std::wstring spec = raw.substr(17);
            size_t c1 = spec.find(L',');
            size_t c2 = (c1 != std::wstring::npos) ? spec.find(L',', c1 + 1) : std::wstring::npos;
            if (c1 != std::wstring::npos && c2 != std::wstring::npos) {
                std::wstring dim = spec.substr(0, c1);
                size_t xPos = dim.find_first_of(L"xX");
                if (xPos != std::wstring::npos) {
                    int w = _wtoi(dim.substr(0, xPos).c_str());
                    int h = _wtoi(dim.substr(xPos + 1).c_str());
                    float t = static_cast<float>(_wtof(spec.substr(c1 + 1, c2 - c1 - 1).c_str()));
                    std::wstring out = spec.substr(c2 + 1);
                    if (w > 0 && h > 0 && !out.empty()) {
                        cfg.preview.enabled = true;
                        cfg.preview.width = static_cast<uint32_t>(w);
                        cfg.preview.height = static_cast<uint32_t>(h);
                        cfg.preview.timeSec = t;
                        cfg.preview.outPath = out;
                    }
                }
            }
        } else {
            cfg.extraArgs.push_back(raw);
        }
    }
    LocalFree(argv);
    return cfg;
}

void AddOrRefreshTrayIcon(AppState& app) {
    app.nid = {};
    app.nid.cbSize = sizeof(app.nid);
    app.nid.hWnd = app.controllerHwnd;
    app.nid.uID = 1;
    app.nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    app.nid.uCallbackMessage = WM_TRAYICON;
    app.nid.hIcon = app.trayIcon ? app.trayIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(app.nid.szTip, L"Live Wallpaper Suite (Left-click: Switch & Controls, Right-click: Menu)");

    if (Shell_NotifyIconW(NIM_ADD, &app.nid) || Shell_NotifyIconW(NIM_MODIFY, &app.nid)) {
        app.trayAdded = true;
    }
}

void RemoveTrayIcon(AppState& app) {
    if (app.trayAdded) {
        Shell_NotifyIconW(NIM_DELETE, &app.nid);
        app.trayAdded = false;
    }
}

HWND CreateWallpaperRenderWindow(AppState& app) {
    DWORD style = (app.config.mode == AttachMode::Windowed)
        ? (WS_OVERLAPPEDWINDOW | WS_VISIBLE)
        : (WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
    DWORD exStyle = (app.config.mode == AttachMode::Windowed)
        ? WS_EX_APPWINDOW
        : (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT);
    int w = (app.config.mode == AttachMode::Windowed) ? 1280 : GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int h = (app.config.mode == AttachMode::Windowed) ? 720  : GetSystemMetrics(SM_CYVIRTUALSCREEN);
    int x = (app.config.mode == AttachMode::Windowed) ? CW_USEDEFAULT : 0;
    int y = (app.config.mode == AttachMode::Windowed) ? CW_USEDEFAULT : 0;

    return CreateWindowExW(
        exStyle, L"LiveWallpaperSuiteRenderWnd", L"Live Wallpaper Suite",
        style, x, y, w, h, nullptr, nullptr, app.hInstance, nullptr);
}

void PerformResize(AppState& app) {
    app.pendingResize = false;
    if (!app.renderHwnd || !IsWindow(app.renderHwnd)) return;
    RECT r = SyncWallpaperBounds(app.renderHwnd, app.attach);
    if (app.userPaused) {
        ShowWindow(app.renderHwnd, SW_HIDE);
    }
    uint32_t w = static_cast<uint32_t>(std::max<LONG>(1, r.right - r.left));
    uint32_t h = static_cast<uint32_t>(std::max<LONG>(1, r.bottom - r.top));
    TaskbarMetrics tb = (app.config.mode == AttachMode::Windowed) ? TaskbarMetrics{} : QueryPrimaryTaskbarMetrics();
    app.engine.Resize(w, h, tb);
}

void ScheduleRecovery(AppState& app, UINT delayMs) {
    if (app.config.mode == AttachMode::Windowed || !app.running || !app.controllerHwnd) return;
    app.recoveryPending = true;
    SetTimer(app.controllerHwnd, TIMER_REATTACH_RETRY, delayMs, nullptr);
}

bool RecreateAndReattach(AppState& app) {
    if (app.config.mode == AttachMode::Windowed) return true;
    Logger::Info(L"Recreating wallpaper render window and re-attaching...");
    app.desktopInput.SetSceneHooks(nullptr, false, false);
    app.engine.ReleaseSwapChain();

    if (app.renderHwnd) {
        if (IsWindow(app.renderHwnd)) {
            app.recreatingRenderWnd = true;
            DestroyWindow(app.renderHwnd);
            app.recreatingRenderWnd = false;
        }
        app.renderHwnd = nullptr;
    }

    HWND newHwnd = CreateWallpaperRenderWindow(app);
    if (!newHwnd) return false;

    AttachResult newAttach = AttachToDesktop(newHwnd, app.config.mode, app.config.layered);
    if (!newAttach.success) {
        app.recreatingRenderWnd = true;
        DestroyWindow(newHwnd);
        app.recreatingRenderWnd = false;
        return false;
    }

    uint32_t w = static_cast<uint32_t>(std::max<LONG>(1, newAttach.targetRect.right - newAttach.targetRect.left));
    uint32_t h = static_cast<uint32_t>(std::max<LONG>(1, newAttach.targetRect.bottom - newAttach.targetRect.top));
    TaskbarMetrics tb = QueryPrimaryTaskbarMetrics();
    if (!app.engine.RebindWindow(newHwnd, w, h, tb, app.activeParams, IsAudioSystemPaused(app))) {
        app.recreatingRenderWnd = true;
        DestroyWindow(newHwnd);
        app.recreatingRenderWnd = false;
        return false;
    }

    app.renderHwnd = newHwnd;
    app.attach = newAttach;
    app.desktopInput.SetRenderHwnd(newHwnd);
    BindDesktopInputToActiveScene(app);
    app.recoveryPending = false;
    if (app.controllerHwnd) KillTimer(app.controllerHwnd, TIMER_REATTACH_RETRY);
    if (app.userPaused) {
        ShowWindow(app.renderHwnd, SW_HIDE);
        ForceDesktopRepaint(app.attach);
    }
    AddOrRefreshTrayIcon(app);
    ArmWaitTimer(app.frameTimer, app.userPaused ? 500 : 1);
    return true;
}

void ShowTrayMenu(AppState& app) {
    app.flyout.Hide();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    std::wstring status = std::to_wstring(app.engine.Width()) + L"x" + std::to_wstring(app.engine.Height()) + L"  •  ";
    if (app.recoveryPending) status += L"Re-attaching...";
    else if (app.userPaused) status += L"Stopped";
    else if (app.sessionLocked) status += L"Paused (Locked)";
    else if (app.displayOff) status += L"Paused (Display Off)";
    else if (app.occluded) status += L"Paused (Covered)";
    else status += std::to_wstring(app.config.targetFps) + L" FPS";

    AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, ID_TRAY_STATUS, status.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU sceneMenu = CreatePopupMenu();
    for (int i = 0; i < static_cast<int>(SceneId::Count); ++i) {
        SceneId sid = static_cast<SceneId>(i);
        bool avail = IsSceneAvailable(sid);
        UINT flags = MF_STRING;
        if (!avail) flags |= MF_DISABLED | MF_GRAYED;
        if (sid == app.config.activeScene) flags |= MF_CHECKED;
        AppendMenuW(sceneMenu, flags, ID_TRAY_SCENE_BASE + i, SceneIdToShortLabel(sid));
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sceneMenu), L"Wallpaper");
    AppendMenuW(menu, MF_STRING, ID_TRAY_CONTROLS, L"Controls...");
    AppendMenuW(menu, MF_STRING, ID_TRAY_PAUSE, app.userPaused ? L"Resume Wallpaper" : L"Stop Wallpaper");

    HMENU fpsMenu = CreatePopupMenu();
    AppendMenuW(fpsMenu, MF_STRING | (app.config.targetFps == 24 ? MF_CHECKED : 0), ID_TRAY_FPS_24, L"24 FPS (Low Power)");
    AppendMenuW(fpsMenu, MF_STRING | (app.config.targetFps == 30 ? MF_CHECKED : 0), ID_TRAY_FPS_30, L"30 FPS (Balanced)");
    AppendMenuW(fpsMenu, MF_STRING | (app.config.targetFps == 60 ? MF_CHECKED : 0), ID_TRAY_FPS_60, L"60 FPS (Smooth)");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(fpsMenu), L"Frame Rate");

    AppendMenuW(menu, MF_STRING | (IsAutoStartEnabled() ? MF_CHECKED : 0), ID_TRAY_AUTOSTART, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (app.config.mode != AttachMode::Windowed) {
        AppendMenuW(menu, MF_STRING, ID_TRAY_REATTACH, L"Re-attach Desktop");
    }
    AppendMenuW(menu, MF_STRING, ID_TRAY_RELOAD, L"Reload Shaders");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(app.controllerHwnd);

    UINT menuFrameMs = static_cast<UINT>(std::max(16, 1000 / app.config.targetFps));
    SetTimer(app.controllerHwnd, TIMER_MENU_RENDER, menuFrameMs, nullptr);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, app.controllerHwnd, nullptr);
    KillTimer(app.controllerHwnd, TIMER_MENU_RENDER);

    PostMessageW(app.controllerHwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    ArmWaitTimer(app.frameTimer, 1);
}

void DispatchInputEvent(AppState& app, const DesktopInputEvent& ev) {
    auto* sc = app.engine.ActiveScene();
    if (!sc) return;
    bool dirty = false;
    sc->OnDesktopInput(ev, app.activeParams, dirty);
    if (dirty) {
        SaveSceneParams(app.iniPath, sc->Descriptor(), app.activeParams);
        app.flyout.UpdateDynamicState(app.activeParams, sc->IsAudioAutoMuted());
    }
    ArmWaitTimer(app.frameTimer, 1);
}

LRESULT CALLBACK ControllerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState* app = g_app;
    if (app && msg == app->taskbarCreatedMsg && app->taskbarCreatedMsg != 0) {
        AddOrRefreshTrayIcon(*app);
        if (app->config.mode != AttachMode::Windowed) ScheduleRecovery(*app, 250);
        return 0;
    }

    switch (msg) {
    case WM_TRAYICON:
        if (app) {
            UINT ev = LOWORD(lParam);
            if (ev == WM_LBUTTONUP) {
                if (auto* sc = app->engine.ActiveScene()) {
                    app->flyout.UpdateDynamicState(app->activeParams, sc->IsAudioAutoMuted());
                }
                app->flyout.ToggleNearCursor();
            } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
                ShowTrayMenu(*app);
            }
        }
        return 0;

    case WM_SUITE_DESKTOP_INPUT:
        if (app) {
            std::vector<DesktopInputEvent> events;
            app->desktopInput.DrainEvents(events);
            if (!app->userPaused && !app->sessionLocked && !app->displayOff && !app->recoveryPending) {
                for (const auto& ev : events) {
                    DispatchInputEvent(*app, ev);
                }
            }
        }
        return 0;

    case WM_COMMAND:
        if (!app) break;
        {
            UINT cmd = LOWORD(wParam);
            if (cmd >= ID_TRAY_SCENE_BASE && cmd < ID_TRAY_SCENE_BASE + static_cast<UINT>(SceneId::Count)) {
                SwitchToScene(*app, static_cast<SceneId>(cmd - ID_TRAY_SCENE_BASE), true);
                return 0;
            }
            switch (cmd) {
            case ID_TRAY_CONTROLS:
                if (auto* sc = app->engine.ActiveScene()) {
                    app->flyout.UpdateDynamicState(app->activeParams, sc->IsAudioAutoMuted());
                }
                app->flyout.ShowNearCursor();
                break;
            case ID_TRAY_PAUSE:
                SetWallpaperStopped(*app, !app->userPaused);
                break;
            case ID_TRAY_FPS_24: app->config.targetFps = 24; SaveGeneralSettings(app->iniPath, {app->config.activeScene, 24}); break;
            case ID_TRAY_FPS_30: app->config.targetFps = 30; SaveGeneralSettings(app->iniPath, {app->config.activeScene, 30}); break;
            case ID_TRAY_FPS_60: app->config.targetFps = 60; SaveGeneralSettings(app->iniPath, {app->config.activeScene, 60}); break;
            case ID_TRAY_AUTOSTART:
                SetAutoStartEnabled(!IsAutoStartEnabled(), app->exePath);
                break;
            case ID_TRAY_REATTACH:
                if (!RecreateAndReattach(*app)) ScheduleRecovery(*app, 350);
                break;
            case ID_TRAY_RELOAD:
                app->engine.ReloadActiveShaders();
                ArmWaitTimer(app->frameTimer, 1);
                break;
            case ID_TRAY_EXIT:
                app->running = false;
                PostQuitMessage(0);
                break;
            }
        }
        return 0;

    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        if (app) {
            app->pendingResize = true;
            SetTimer(hwnd, TIMER_DEBOUNCE_RESIZE, 150, nullptr);
        }
        return 0;

    case WM_SETTINGCHANGE:
        if (app && wParam == SPI_SETWORKAREA) {
            app->pendingResize = true;
            SetTimer(hwnd, TIMER_DEBOUNCE_RESIZE, 150, nullptr);
        }
        return 0;

    case WM_TIMER:
        if (app && wParam == TIMER_DEBOUNCE_RESIZE) {
            KillTimer(hwnd, TIMER_DEBOUNCE_RESIZE);
            if (app->pendingResize) PerformResize(*app);
        } else if (app && wParam == TIMER_REATTACH_RETRY) {
            if (!app->running || app->config.mode == AttachMode::Windowed) {
                KillTimer(hwnd, TIMER_REATTACH_RETRY);
                app->recoveryPending = false;
            } else if (!RecreateAndReattach(*app)) {
                SetTimer(hwnd, TIMER_REATTACH_RETRY, 400, nullptr);
            }
        } else if (app && wParam == TIMER_MENU_RENDER) {
            bool renderReady = app->renderHwnd && IsWindow(app->renderHwnd) && !app->recoveryPending;
            bool paused = !renderReady || app->userPaused || app->sessionLocked || app->displayOff || app->occluded;
            if (!paused) {
                auto now = std::chrono::steady_clock::now();
                float dt = std::chrono::duration<float>(now - app->lastFrameTime).count();
                float elapsed = std::chrono::duration<float>(now - app->startTime).count();
                app->lastFrameTime = now;
                app->engine.RenderFrame(dt, elapsed);
            }
        }
        return 0;

    case WM_POWERBROADCAST:
        if (app && wParam == PBT_POWERSETTINGCHANGE && lParam) {
            const auto* ps = reinterpret_cast<const POWERBROADCAST_SETTING*>(lParam);
            if (IsEqualGUID(ps->PowerSetting, GUID_CONSOLE_DISPLAY_STATE) && ps->DataLength >= sizeof(DWORD)) {
                app->displayOff = (*reinterpret_cast<const DWORD*>(ps->Data) == 0);
                SyncAudioPauseState(*app);
            }
        }
        return TRUE;

    case WM_WTSSESSION_CHANGE:
        if (app) {
            if (wParam == WTS_SESSION_LOCK)   { app->sessionLocked = true;  SyncAudioPauseState(*app); }
            if (wParam == WTS_SESSION_UNLOCK) { app->sessionLocked = false; SyncAudioPauseState(*app); }
        }
        return 0;

    case WM_DESTROY:
        if (app) { app->running = false; PostQuitMessage(0); }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK RenderWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState* app = g_app;
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        if (app && app->config.mode == AttachMode::Windowed && wParam != SIZE_MINIMIZED) {
            uint32_t w = LOWORD(lParam), h = HIWORD(lParam);
            if (w > 0 && h > 0) app->engine.Resize(w, h, TaskbarMetrics{});
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (app && app->config.mode == AttachMode::Windowed) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int w = std::max<int>(1, rc.right - rc.left);
            int h = std::max<int>(1, rc.bottom - rc.top);
            int px = static_cast<short>(LOWORD(lParam));
            int py = static_cast<short>(HIWORD(lParam));
            float u = static_cast<float>(px) / static_cast<float>(w);
            float v = static_cast<float>(py) / static_cast<float>(h);

            auto* sc = app->engine.ActiveScene();
            if (sc && sc->HitTestSwallowDrag(u, v, w, h)) {
                app->windowedDragging = true;
                app->windowedLastDragPt = {px, py};
                SetCapture(hwnd);
                DesktopInputEvent ev{DesktopInputType::DragStart, u, v, 0, 0, 0, w, h};
                DispatchInputEvent(*app, ev);
            } else {
                ULONGLONG nowMs = GetTickCount64();
                bool isDouble = (nowMs - app->windowedLastClickMs <= GetDoubleClickTime()) &&
                                (std::abs(px - app->windowedLastClickPt.x) <= 6) &&
                                (std::abs(py - app->windowedLastClickPt.y) <= 6);
                DesktopInputEvent ev{};
                ev.u = u; ev.v = v; ev.screenW = w; ev.screenH = h;
                if (isDouble) {
                    ev.type = DesktopInputType::DoubleClick;
                    app->windowedLastClickMs = 0;
                } else {
                    ev.type = DesktopInputType::Click;
                    app->windowedLastClickMs = nowMs;
                    app->windowedLastClickPt = {px, py};
                }
                DispatchInputEvent(*app, ev);
            }
        }
        return 0;

    case WM_MOUSEMOVE:
        if (app && app->config.mode == AttachMode::Windowed) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int w = std::max<int>(1, rc.right - rc.left);
            int h = std::max<int>(1, rc.bottom - rc.top);
            int px = static_cast<short>(LOWORD(lParam));
            int py = static_cast<short>(HIWORD(lParam));
            float u = static_cast<float>(px) / static_cast<float>(w);
            float v = static_cast<float>(py) / static_cast<float>(h);

            if (app->windowedDragging) {
                DesktopInputEvent ev{DesktopInputType::DragMove, u, v,
                                     px - app->windowedLastDragPt.x,
                                     py - app->windowedLastDragPt.y, 0, w, h};
                app->windowedLastDragPt = {px, py};
                DispatchInputEvent(*app, ev);
            } else if (auto* sc = app->engine.ActiveScene(); sc && sc->WantsHover()) {
                DesktopInputEvent ev{DesktopInputType::HoverMove, u, v, 0, 0, 0, w, h};
                DispatchInputEvent(*app, ev);
            }
        }
        return 0;

    case WM_LBUTTONUP:
        if (app && app->config.mode == AttachMode::Windowed && app->windowedDragging) {
            app->windowedDragging = false;
            ReleaseCapture();
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int w = std::max<int>(1, rc.right - rc.left);
            int h = std::max<int>(1, rc.bottom - rc.top);
            int px = static_cast<short>(LOWORD(lParam));
            int py = static_cast<short>(HIWORD(lParam));
            DesktopInputEvent ev{DesktopInputType::DragEnd,
                                 static_cast<float>(px) / static_cast<float>(w),
                                 static_cast<float>(py) / static_cast<float>(h),
                                 0, 0, 0, w, h};
            DispatchInputEvent(*app, ev);
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (app && app->config.mode == AttachMode::Windowed) {
            if (auto* sc = app->engine.ActiveScene(); sc && sc->WantsWheel()) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                int w = std::max<int>(1, rc.right - rc.left);
                int h = std::max<int>(1, rc.bottom - rc.top);
                DesktopInputEvent ev{DesktopInputType::Wheel, 0.5f, 0.5f, 0, 0,
                                     GET_WHEEL_DELTA_WPARAM(wParam), w, h};
                DispatchInputEvent(*app, ev);
            }
        }
        return 0;

    case WM_CLOSE:
        if (app && app->config.mode == AttachMode::Windowed) {
            app->running = false;
            PostQuitMessage(0);
        }
        return 0;

    case WM_DESTROY:
        if (app && hwnd == app->renderHwnd && !app->recreatingRenderWnd &&
            app->config.mode != AttachMode::Windowed && app->running) {
            Logger::Info(L"Render window destroyed externally. Scheduling recovery.");
            app->desktopInput.SetSceneHooks(nullptr, false, false);
            app->engine.ReleaseSwapChain();
            app->renderHwnd = nullptr;
            ScheduleRecovery(*app, 350);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didComInit = SUCCEEDED(coHr);

    AppConfig config = ParseCommandLine();
    std::wstring exePath = GetExePath();
    std::wstring exeDir = GetParentDir(exePath);
    std::wstring iniPath = exeDir + L"\\settings.ini";

    if (config.enableLogFile) {
        Logger::Init(exeDir + L"\\live_wallpaper_suite.log");
    }

    if (config.testSwitchAll) {
        bool ok = SuiteEngine::RunSwitchAllSelfTest(1280, 720, exeDir);
        if (didComInit) CoUninitialize();
        return ok ? 0 : 1;
    }

    if (config.benchAllGpu) {
        bool ok = SuiteEngine::RunGpuBenchAll(
            1920, 1080, exeDir, 15, 60,
            config.benchSingleScene, config.benchSceneId, config.extraArgs);
        if (didComInit) CoUninitialize();
        return ok ? 0 : 1;
    }

    if (config.preview.enabled) {
        if (!IsSceneAvailable(config.activeScene)) config.activeScene = GetDefaultAvailableSceneId();
        bool ok = SuiteEngine::RenderPreviewPng(
            config.activeScene, config.preview.width, config.preview.height,
            config.preview.timeSec, exeDir, config.preview.outPath, config.extraArgs);
        if (didComInit) CoUninitialize();
        return ok ? 0 : 1;
    }

    GeneralSettings gen = LoadGeneralSettings(iniPath, GetDefaultAvailableSceneId());
    if (!config.sceneOverridden && IsSceneAvailable(gen.activeScene)) {
        config.activeScene = gen.activeScene;
    }
    if (!IsSceneAvailable(config.activeScene)) {
        config.activeScene = GetDefaultAvailableSceneId();
    }
    if (!config.fpsOverridden) {
        config.targetFps = gen.targetFps;
    }

    HANDLE singleInstanceMutex = CreateMutexW(nullptr, TRUE, L"Local\\LiveWallpaperSuite_Instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (singleInstanceMutex) CloseHandle(singleInstanceMutex);
        if (didComInit) CoUninitialize();
        return 0;
    }

    AppState app;
    g_app = &app;
    app.config = config;
    app.hInstance = hInstance;
    app.exePath = exePath;
    app.exeDir = exeDir;
    app.iniPath = iniPath;
    app.startTime = std::chrono::steady_clock::now();
    app.lastFrameTime = app.startTime;
    app.lastOcclusionCheck = app.startTime - std::chrono::seconds(5);
    app.lastHealthCheck = app.startTime;
    app.trayIcon = LoadAppIcon(hInstance, true);

    WNDCLASSEXW ctrlCls{};
    ctrlCls.cbSize = sizeof(ctrlCls);
    ctrlCls.lpfnWndProc = ControllerWndProc;
    ctrlCls.hInstance = hInstance;
    ctrlCls.hIcon = LoadAppIcon(hInstance, false);
    ctrlCls.hIconSm = app.trayIcon;
    ctrlCls.lpszClassName = L"LiveWallpaperSuiteControllerWnd";
    RegisterClassExW(&ctrlCls);

    WNDCLASSEXW rendCls{};
    rendCls.cbSize = sizeof(rendCls);
    rendCls.lpfnWndProc = RenderWndProc;
    rendCls.hInstance = hInstance;
    rendCls.hIcon = ctrlCls.hIcon;
    rendCls.hIconSm = app.trayIcon;
    rendCls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    rendCls.lpszClassName = L"LiveWallpaperSuiteRenderWnd";
    RegisterClassExW(&rendCls);

    app.controllerHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW, ctrlCls.lpszClassName, L"LiveWallpaperSuiteController",
        WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);
    if (!app.controllerHwnd) {
        if (app.trayIcon) DestroyIcon(app.trayIcon);
        CloseHandle(singleInstanceMutex);
        if (didComInit) CoUninitialize();
        return 1;
    }

    app.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    WTSRegisterSessionNotification(app.controllerHwnd, NOTIFY_FOR_THIS_SESSION);
    app.powerNotify = RegisterPowerSettingNotification(
        app.controllerHwnd, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
    AddOrRefreshTrayIcon(app);

    app.flyout.Create(hInstance, app.controllerHwnd, BuildSwitcherEntries(),
        [&app](SceneId newScene) {
            SwitchToScene(app, newScene, true);
        },
        [&app](const SceneParams& updated, bool commitToDisk) {
            app.activeParams = updated;
            if (auto* sc = app.engine.ActiveScene()) {
                sc->ApplyParams(app.activeParams, IsAudioSystemPaused(app));
                if (commitToDisk) {
                    SaveSceneParams(app.iniPath, sc->Descriptor(), app.activeParams);
                }
            }
            ArmWaitTimer(app.frameTimer, 1);
        },
        [&app]() {
            if (auto* sc = app.engine.ActiveScene()) {
                app.activeParams = MakeDefaultParams(sc->Descriptor());
                sc->OnReset(app.activeParams);
                sc->ApplyParams(app.activeParams, IsAudioSystemPaused(app));
                SaveSceneParams(app.iniPath, sc->Descriptor(), app.activeParams);
                app.flyout.UpdateDynamicState(app.activeParams, sc->IsAudioAutoMuted());
            }
            ArmWaitTimer(app.frameTimer, 1);
        },
        [&app](const std::string& actionKey) {
            if (auto* sc = app.engine.ActiveScene()) {
                bool dirty = false;
                sc->OnAction(actionKey, app.activeParams, dirty);
                if (dirty) {
                    SaveSceneParams(app.iniPath, sc->Descriptor(), app.activeParams);
                    app.flyout.UpdateDynamicState(app.activeParams, sc->IsAudioAutoMuted());
                }
                ArmWaitTimer(app.frameTimer, 1);
            }
        },
        [&app]() {
            SetWallpaperStopped(app, !app.userPaused);
        });

    app.renderHwnd = CreateWallpaperRenderWindow(app);
    if (!app.renderHwnd) {
        app.flyout.Destroy();
        RemoveTrayIcon(app);
        if (app.powerNotify) UnregisterPowerSettingNotification(app.powerNotify);
        DestroyWindow(app.controllerHwnd);
        if (app.trayIcon) DestroyIcon(app.trayIcon);
        CloseHandle(singleInstanceMutex);
        if (didComInit) CoUninitialize();
        return 1;
    }

    app.attach = AttachToDesktop(app.renderHwnd, app.config.mode, app.config.layered);
    if (!app.attach.success && app.config.mode != AttachMode::Windowed) {
        for (int attempt = 0; attempt < 15 && !app.attach.success; ++attempt) {
            Sleep(300);
            app.attach = AttachToDesktop(app.renderHwnd, app.config.mode, app.config.layered);
        }
    }
    if (!app.attach.success) {
        app.flyout.Destroy();
        RemoveTrayIcon(app);
        if (app.powerNotify) UnregisterPowerSettingNotification(app.powerNotify);
        DestroyWindow(app.renderHwnd);
        DestroyWindow(app.controllerHwnd);
        if (app.trayIcon) DestroyIcon(app.trayIcon);
        CloseHandle(singleInstanceMutex);
        if (didComInit) CoUninitialize();
        return 1;
    }

    RECT initRect = app.attach.targetRect;
    uint32_t initW = static_cast<uint32_t>(std::max<LONG>(1, initRect.right - initRect.left));
    uint32_t initH = static_cast<uint32_t>(std::max<LONG>(1, initRect.bottom - initRect.top));
    TaskbarMetrics tb = (app.config.mode == AttachMode::Windowed) ? TaskbarMetrics{} : QueryPrimaryTaskbarMetrics();

    if (!app.engine.Init(app.renderHwnd, initW, initH, app.exeDir,
                         app.config.present, app.config.renderScale, app.config.soundForceOff, tb) ||
        !SwitchToScene(app, app.config.activeScene, false)) {
        app.flyout.Destroy();
        NotifyDesktopAfterDetach(app.attach);
        RemoveTrayIcon(app);
        if (app.powerNotify) UnregisterPowerSettingNotification(app.powerNotify);
        DestroyWindow(app.renderHwnd);
        DestroyWindow(app.controllerHwnd);
        if (app.trayIcon) DestroyIcon(app.trayIcon);
        CloseHandle(singleInstanceMutex);
        if (didComInit) CoUninitialize();
        return 1;
    }

    if (app.config.mode != AttachMode::Windowed) {
        app.desktopInput.Install(app.controllerHwnd, app.renderHwnd);
    }

    app.frameTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!app.frameTimer) app.frameTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    ArmWaitTimer(app.frameTimer, 1);

    MSG msg{};
    while (app.running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { app.running = false; break; }
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (!app.running) break;

        DWORD waitRes = MsgWaitForMultipleObjects(1, &app.frameTimer, FALSE, 500, QS_ALLINPUT);
        if (waitRes == WAIT_OBJECT_0) {
            auto now = std::chrono::steady_clock::now();
            float elapsedSec = std::chrono::duration<float>(now - app.startTime).count();

            if (app.config.durationSec > 0 && elapsedSec >= static_cast<float>(app.config.durationSec)) {
                app.running = false;
                break;
            }

            if (app.config.mode != AttachMode::Windowed && !app.recoveryPending &&
                std::chrono::duration_cast<std::chrono::milliseconds>(now - app.lastHealthCheck).count() >= 1000) {
                app.lastHealthCheck = now;
                if (!IsDesktopAttachmentHealthy(app.renderHwnd, app.attach)) {
                    ScheduleRecovery(app, 250);
                }
            }

            if (app.config.occlusionPause && app.config.mode != AttachMode::Windowed &&
                std::chrono::duration_cast<std::chrono::milliseconds>(now - app.lastOcclusionCheck).count() >= 500) {
                bool prevOcc = app.occluded;
                app.occluded = IsDesktopOccluded(app.renderHwnd);
                app.lastOcclusionCheck = now;
                if (prevOcc != app.occluded) SyncAudioPauseState(app);
            }

            bool renderReady = app.renderHwnd && IsWindow(app.renderHwnd) && !app.recoveryPending;
            bool paused = !renderReady || app.userPaused || app.sessionLocked || app.displayOff || app.occluded;
            if (!paused) {
                float dtSec = std::chrono::duration<float>(now - app.lastFrameTime).count();
                app.lastFrameTime = now;
                app.engine.RenderFrame(dtSec, elapsedSec);
                int frameMs = std::max(8, 1000 / app.config.targetFps);
                ArmWaitTimer(app.frameTimer, frameMs);
            } else {
                app.lastFrameTime = now;
                ArmWaitTimer(app.frameTimer, 500);
            }
        }
    }

    app.desktopInput.Uninstall();
    if (app.frameTimer) CloseHandle(app.frameTimer);
    app.flyout.Destroy();
    app.engine.Shutdown();
    if (app.powerNotify) UnregisterPowerSettingNotification(app.powerNotify);
    WTSUnRegisterSessionNotification(app.controllerHwnd);
    RemoveTrayIcon(app);

    AttachResult savedAttach = app.attach;
    if (app.renderHwnd && IsWindow(app.renderHwnd)) {
        app.recreatingRenderWnd = true;
        DestroyWindow(app.renderHwnd);
        app.recreatingRenderWnd = false;
    }
    if (app.controllerHwnd && IsWindow(app.controllerHwnd)) DestroyWindow(app.controllerHwnd);
    if (app.trayIcon) DestroyIcon(app.trayIcon);
    NotifyDesktopAfterDetach(savedAttach);

    CloseHandle(singleInstanceMutex);
    if (didComInit) CoUninitialize();
    return 0;
}

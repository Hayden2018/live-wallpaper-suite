#pragma once

// core/desktop_host.h
// Windows 10/11 desktop wallpaper hosting (Win11 24H2 Progman + classic WorkerW),
// cached taskbar offset query, desktop occlusion check, and optional file logging.

#include <windows.h>

#include <string>

namespace suite {

enum class AttachMode {
    Auto,
    Raised24H2,
    ClassicWorkerW,
    Windowed
};

enum class LayeredOption {
    Auto,
    ForceOn,
    ForceOff
};

struct AttachResult {
    bool success = false;
    AttachMode usedMode = AttachMode::Windowed;
    HWND hostParent = nullptr;
    HWND shellView = nullptr;
    HWND progman = nullptr;
    RECT targetRect{};
    bool usedLayered = false;
};

struct TaskbarMetrics {
    float bottomFrac = 0.0f;       // Bottom taskbar height / monitor height (0..0.15)
    float signedOffsetNdc = 0.0f;  // Signed vertical offset fraction (positive = bottom taskbar)
};

class Logger {
public:
    static void Init(const std::wstring& logFilePath);
    static void Info(const std::wstring& msg);
};

AttachResult AttachToDesktop(HWND wallpaperHwnd, AttachMode requestedMode, LayeredOption layeredOpt);
RECT SyncWallpaperBounds(HWND wallpaperHwnd, const AttachResult& attach);
bool IsDesktopAttachmentHealthy(HWND wallpaperHwnd, const AttachResult& attach);
void NotifyDesktopAfterDetach(const AttachResult& attach);
bool IsDesktopOccluded(HWND wallpaperHwnd);
TaskbarMetrics QueryPrimaryTaskbarMetrics();

} // namespace suite

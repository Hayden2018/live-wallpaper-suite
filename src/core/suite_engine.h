#pragma once

// core/suite_engine.h
// Owns the single shared Direct3D 11 device, context, and swapchain across all
// 8 scenes, performing lazy tear-down/init scene switching with zero desktop flash,
// device-lost recovery, headless WIC PNG preview rendering, and --test-switch-all!

#include "core/desktop_host.h"
#include "core/wallpaper_scene.h"

#include <windows.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace suite {

enum class PresentMode {
    HwndFlip,
    DComp,
    HwndBitBlt
};

class SuiteEngine {
public:
    bool Init(HWND hwnd, uint32_t width, uint32_t height,
              const std::wstring& exeDir, PresentMode presentMode,
              float renderScale, bool soundForceOff, TaskbarMetrics taskbar);

    bool SwitchScene(SceneId id, const SceneParams& params, bool audioSystemPaused);
    bool Resize(uint32_t width, uint32_t height, TaskbarMetrics taskbar);
    bool ReloadActiveShaders();
    bool RenderFrame(float dtSec, float elapsedSec);

    void ReleaseSwapChain();
    bool RebindWindow(HWND newHwnd, uint32_t width, uint32_t height,
                      TaskbarMetrics taskbar, const SceneParams& activeParams, bool audioSystemPaused);
    void Shutdown();

    IWallpaperScene* ActiveScene() { return m_activeScene.get(); }
    const IWallpaperScene* ActiveScene() const { return m_activeScene.get(); }
    SceneId ActiveSceneId() const { return m_activeSceneId; }

    // Thread-safe drag hit-test safe across scene switches and DXGI TDR RecoverDevice()
    bool HitTestSwallowDrag(float u, float v, int screenW, int screenH) const;

    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }

    // Headless single-frame PNG preview renderer for any scene
    static bool RenderPreviewPng(SceneId id, uint32_t width, uint32_t height,
                                 float simDurationSec, const std::wstring& exeDir,
                                 const std::wstring& outPngPath,
                                 const std::vector<std::wstring>& extraArgs);

    // Automated verification: switches across every compiled scene twice inside
    // one shared D3D11 device, rendering multiple frames per scene cleanly.
    static bool RunSwitchAllSelfTest(uint32_t width, uint32_t height, const std::wstring& exeDir);

    // Hardware D3D11_QUERY_TIMESTAMP GPU frametime benchmark across all compiled scenes
    // (or a single scene when filterSingle is true). Logs & prints formatted ms table.
    static bool RunGpuBenchAll(uint32_t width, uint32_t height,
                               const std::wstring& exeDir,
                               int warmupFrames = 15,
                               int measureFrames = 60,
                               bool filterSingle = false,
                               SceneId filterScene = SceneId::LakesideCampfire,
                               const std::vector<std::wstring>& extraArgs = {});

private:
    bool CreateDevice();
    bool CreateSwapChainAndBackBuffer();
    bool RecoverDevice(const SceneParams& activeParams, bool audioSystemPaused);
    std::wstring BuildSceneShaderDir(SceneId id) const;

    HWND m_hwnd = nullptr;
    uint32_t m_width = 1;
    uint32_t m_height = 1;
    float m_renderScale = 1.0f;
    bool m_soundForceOff = false;
    PresentMode m_presentMode = PresentMode::HwndFlip;
    TaskbarMetrics m_taskbar{};
    std::wstring m_exeDir;

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_backBufferRtv;
    Microsoft::WRL::ComPtr<IDCompositionDevice> m_dcompDevice;
    Microsoft::WRL::ComPtr<IDCompositionTarget> m_dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> m_dcompVisual;

    SceneId m_activeSceneId = SceneId::LakesideCampfire;
    SceneParams m_lastParams{};
    bool m_lastAudioPaused = false;
    mutable std::mutex m_sceneMutex;
    std::unique_ptr<IWallpaperScene> m_activeScene;
    uint64_t m_frameCount = 0;
};

} // namespace suite

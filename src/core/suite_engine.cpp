// core/suite_engine.cpp
// Shared Direct3D 11 device/swapchain host with lazy zero-flash scene switching.

#include "core/suite_engine.h"
#include "core/d3d_utils.h"
#include "scenes/scene_registry.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numeric>

using Microsoft::WRL::ComPtr;

namespace suite {

std::wstring SuiteEngine::BuildSceneShaderDir(SceneId id) const {
    return m_exeDir + L"\\shaders\\" + Utf8ToWide(SceneIdToKey(id));
}

bool SuiteEngine::CreateDevice() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL gotLevel{};

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, 2, D3D11_SDK_VERSION, &m_device, &gotLevel, &m_context);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, 2, D3D11_SDK_VERSION, &m_device, &gotLevel, &m_context);
        if (FAILED(hr)) {
            Logger::Info(L"ERROR: D3D11CreateDevice failed: " + HrHex(hr));
            return false;
        }
    }
    return true;
}

bool SuiteEngine::CreateSwapChainAndBackBuffer() {
    if (!m_hwnd || !m_device) return false;

    ComPtr<IDXGIDevice> dxgiDev;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(m_device.As(&dxgiDev))) return false;
    if (FAILED(dxgiDev->GetAdapter(&adapter))) return false;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = m_width;
    scd.Height = m_height;
    scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.Scaling = DXGI_SCALING_STRETCH;
    scd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    HRESULT hr = E_FAIL;
    if (m_presentMode == PresentMode::DComp) {
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        hr = factory->CreateSwapChainForComposition(m_device.Get(), &scd, nullptr, &m_swapChain);
        if (SUCCEEDED(hr)) {
            if (FAILED(DCompositionCreateDevice(dxgiDev.Get(), IID_PPV_ARGS(&m_dcompDevice))) ||
                FAILED(m_dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, &m_dcompTarget)) ||
                FAILED(m_dcompDevice->CreateVisual(&m_dcompVisual)) ||
                FAILED(m_dcompVisual->SetContent(m_swapChain.Get())) ||
                FAILED(m_dcompTarget->SetRoot(m_dcompVisual.Get())) ||
                FAILED(m_dcompDevice->Commit())) {
                m_dcompVisual.Reset(); m_dcompTarget.Reset(); m_dcompDevice.Reset(); m_swapChain.Reset();
                return false;
            }
        }
    } else if (m_presentMode == PresentMode::HwndBitBlt) {
        scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &scd, nullptr, nullptr, &m_swapChain);
    } else {
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        hr = factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &scd, nullptr, nullptr, &m_swapChain);
        if (FAILED(hr)) {
            scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            hr = factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &scd, nullptr, nullptr, &m_swapChain);
        }
    }
    if (FAILED(hr) || !m_swapChain) return false;

    factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER);

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return false;
    return SUCCEEDED(m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_backBufferRtv));
}

bool SuiteEngine::Init(HWND hwnd, uint32_t width, uint32_t height,
                       const std::wstring& exeDir, PresentMode presentMode,
                       float renderScale, bool soundForceOff, TaskbarMetrics taskbar) {
    Shutdown();
    auto t0 = std::chrono::steady_clock::now();

    m_hwnd = hwnd;
    m_width = std::max<uint32_t>(1, width);
    m_height = std::max<uint32_t>(1, height);
    m_exeDir = exeDir;
    m_presentMode = presentMode;
    m_renderScale = std::clamp(renderScale, 0.25f, 1.0f);
    m_soundForceOff = soundForceOff;
    m_taskbar = taskbar;
    m_frameCount = 0;

    if (!CreateDevice()) return false;
    if (m_hwnd && !CreateSwapChainAndBackBuffer()) return false;

    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    wchar_t buf[160]{};
    swprintf_s(buf, L"SuiteEngine::Init device+swapchain=%.1fms (%ux%u)", ms, m_width, m_height);
    Logger::Info(buf);
    return true;
}

bool SuiteEngine::HitTestSwallowDrag(float u, float v, int screenW, int screenH) const {
    std::lock_guard<std::mutex> lock(m_sceneMutex);
    return m_activeScene ? m_activeScene->HitTestSwallowDrag(u, v, screenW, screenH) : false;
}

bool SuiteEngine::SwitchScene(SceneId id, const SceneParams& params, bool audioSystemPaused) {
    if (!m_device || !m_context) return false;
    auto t0 = std::chrono::steady_clock::now();

    std::unique_ptr<IWallpaperScene> oldScene;
    {
        std::lock_guard<std::mutex> lock(m_sceneMutex);
        oldScene = std::move(m_activeScene);
    }
    if (oldScene) {
        m_context->ClearState();
        m_context->Flush();
        oldScene->Shutdown();
        oldScene.reset();
    }

    auto next = CreateSceneById(id);
    if (!next) {
        Logger::Info(L"ERROR: Requested scene is not compiled/available: " + Utf8ToWide(SceneIdToKey(id)));
        return false;
    }

    SceneParams effective = params;
    if (m_soundForceOff) {
        for (const auto& c : next->Descriptor().controls) {
            if (c.isAudioToggle) effective.Set(c.key, 0.0f);
        }
    }

    SceneInitContext ctx{};
    ctx.device = m_device.Get();
    ctx.context = m_context.Get();
    ctx.width = m_width;
    ctx.height = m_height;
    ctx.renderScale = m_renderScale;
    ctx.taskbarBottomFrac = m_taskbar.bottomFrac;
    ctx.taskbarOffsetNdc = m_taskbar.signedOffsetNdc;
    ctx.shaderDir = BuildSceneShaderDir(id);
    ctx.assetDir = m_exeDir + L"\\assets";
    ctx.soundForceOff = m_soundForceOff;

    if (!next->Init(ctx, effective)) {
        Logger::Info(L"ERROR: Scene::Init failed for " + Utf8ToWide(SceneIdToKey(id)));
        next->Shutdown();
        return false;
    }

    next->ApplyParams(effective, audioSystemPaused);
    {
        std::lock_guard<std::mutex> lock(m_sceneMutex);
        m_activeScene = std::move(next);
    }
    m_activeSceneId = id;
    m_lastParams = effective;
    m_lastAudioPaused = audioSystemPaused;

    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    wchar_t buf[160]{};
    swprintf_s(buf, L"SwitchScene -> %s ready in %.1fms", Utf8ToWide(SceneIdToKey(id)).c_str(), ms);
    Logger::Info(buf);
    return true;
}

bool SuiteEngine::Resize(uint32_t width, uint32_t height, TaskbarMetrics taskbar) {
    m_taskbar = taskbar;
    if (width == 0 || height == 0) return true;
    if (!m_device || !m_context) return false;

    if (m_swapChain) {
        if (width != m_width || height != m_height) {
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
            m_backBufferRtv.Reset();

            HRESULT hr = m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
            if (FAILED(hr)) {
                if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                    m_width = width;
                    m_height = height;
                    return RecoverDevice(m_lastParams, m_lastAudioPaused);
                }
                return false;
            }
            m_width = width;
            m_height = height;

            ComPtr<ID3D11Texture2D> backBuffer;
            if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return false;
            if (FAILED(m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_backBufferRtv))) return false;
            if (m_dcompDevice) m_dcompDevice->Commit();
        }
    } else {
        m_width = width;
        m_height = height;
    }

    if (m_activeScene) {
        return m_activeScene->Resize(m_width, m_height, m_taskbar.bottomFrac, m_taskbar.signedOffsetNdc);
    }
    return true;
}

bool SuiteEngine::ReloadActiveShaders() {
    if (!m_activeScene) return false;
    return m_activeScene->ReloadShaders();
}

bool SuiteEngine::RenderFrame(float dtSec, float elapsedSec) {
    if (!m_context || !m_swapChain || !m_backBufferRtv || !m_activeScene) return false;

    float dt = std::clamp(dtSec, 0.001f, 0.05f);
    m_activeScene->UpdateAndRender(m_backBufferRtv.Get(), m_width, m_height, dt, elapsedSec);

    HRESULT hr = m_swapChain->Present(0, 0);
    if (m_frameCount == 0) {
        Logger::Info(L"First frame Present(0,0) -> hr=" + HrHex(hr));
    }
    ++m_frameCount;

    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        return RecoverDevice(m_lastParams, m_lastAudioPaused);
    }
    return true;
}

void SuiteEngine::ReleaseSwapChain() {
    if (m_context) {
        m_context->ClearState();
        m_context->Flush();
    }
    m_dcompVisual.Reset();
    m_dcompTarget.Reset();
    m_dcompDevice.Reset();
    m_backBufferRtv.Reset();
    m_swapChain.Reset();
    m_hwnd = nullptr;
}

bool SuiteEngine::RebindWindow(HWND newHwnd, uint32_t width, uint32_t height,
                               TaskbarMetrics taskbar, const SceneParams& activeParams, bool audioSystemPaused) {
    if (!newHwnd || !IsWindow(newHwnd)) return false;
    uint32_t targetW = std::max<uint32_t>(1, width);
    uint32_t targetH = std::max<uint32_t>(1, height);
    m_taskbar = taskbar;
    m_lastParams = activeParams;
    m_lastAudioPaused = audioSystemPaused;

    ReleaseSwapChain();
    m_hwnd = newHwnd;

    if (!m_device || !m_context) {
        m_width = targetW;
        m_height = targetH;
        return RecoverDevice(activeParams, audioSystemPaused);
    }

    bool sizeChanged = (targetW != m_width || targetH != m_height);
    m_width = targetW;
    m_height = targetH;
    m_frameCount = 0;

    if (!CreateSwapChainAndBackBuffer()) return RecoverDevice(activeParams, audioSystemPaused);
    if (m_activeScene && sizeChanged) {
        if (!m_activeScene->Resize(m_width, m_height, m_taskbar.bottomFrac, m_taskbar.signedOffsetNdc)) {
            return RecoverDevice(activeParams, audioSystemPaused);
        }
    }
    return true;
}

bool SuiteEngine::RecoverDevice(const SceneParams& activeParams, bool audioSystemPaused) {
    HWND savedHwnd = m_hwnd;
    uint32_t savedW = m_width, savedH = m_height;
    std::wstring savedDir = m_exeDir;
    PresentMode savedMode = m_presentMode;
    float savedScale = m_renderScale;
    bool savedSoundOff = m_soundForceOff;
    TaskbarMetrics savedTaskbar = m_taskbar;
    SceneId savedScene = m_activeSceneId;

    Shutdown();
    if (!Init(savedHwnd, savedW, savedH, savedDir, savedMode, savedScale, savedSoundOff, savedTaskbar)) {
        return false;
    }
    return SwitchScene(savedScene, activeParams, audioSystemPaused);
}

void SuiteEngine::Shutdown() {
    std::unique_ptr<IWallpaperScene> oldScene;
    {
        std::lock_guard<std::mutex> lock(m_sceneMutex);
        oldScene = std::move(m_activeScene);
    }
    if (oldScene) {
        if (m_context) {
            m_context->ClearState();
            m_context->Flush();
        }
        oldScene->Shutdown();
        oldScene.reset();
    }
    m_dcompVisual.Reset();
    m_dcompTarget.Reset();
    m_dcompDevice.Reset();
    m_backBufferRtv.Reset();
    m_swapChain.Reset();
    m_context.Reset();
    m_device.Reset();
    m_hwnd = nullptr;
}

bool SuiteEngine::RenderPreviewPng(SceneId id, uint32_t width, uint32_t height,
                                   float simDurationSec, const std::wstring& exeDir,
                                   const std::wstring& outPngPath,
                                   const std::vector<std::wstring>& extraArgs) {
    TaskbarMetrics tb{};
    tb.bottomFrac = std::clamp(48.0f / static_cast<float>(std::max<uint32_t>(1, height)), 0.02f, 0.065f);
    tb.signedOffsetNdc = tb.bottomFrac;

    SuiteEngine eng;
    if (!eng.Init(nullptr, width, height, exeDir, PresentMode::HwndFlip, 1.0f, true, tb)) return false;

    auto scene = CreateSceneById(id);
    if (!scene) { eng.Shutdown(); return false; }
    SceneParams params = MakeDefaultParams(scene->Descriptor());
    scene->HandlePreviewArgs(extraArgs, params);
    scene.reset();

    if (!eng.SwitchScene(id, params, true)) { eng.Shutdown(); return false; }
    // Re-run HandlePreviewArgs on the live scene so trigger flags (--ripple/--meteor/--stoke) can take effect
    eng.ActiveScene()->HandlePreviewArgs(extraArgs, params);
    eng.ActiveScene()->ApplyParams(params, true);

    D3D11_TEXTURE2D_DESC outDesc{};
    outDesc.Width = width;
    outDesc.Height = height;
    outDesc.MipLevels = 1;
    outDesc.ArraySize = 1;
    outDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    outDesc.SampleDesc.Count = 1;
    outDesc.Usage = D3D11_USAGE_DEFAULT;
    outDesc.BindFlags = D3D11_BIND_RENDER_TARGET;

    ComPtr<ID3D11Texture2D> outTex;
    ComPtr<ID3D11RenderTargetView> outRtv;
    if (FAILED(eng.m_device->CreateTexture2D(&outDesc, nullptr, &outTex))) { eng.Shutdown(); return false; }
    if (FAILED(eng.m_device->CreateRenderTargetView(outTex.Get(), nullptr, &outRtv))) { eng.Shutdown(); return false; }

    D3D11_TEXTURE2D_DESC stageDesc = outDesc;
    stageDesc.Usage = D3D11_USAGE_STAGING;
    stageDesc.BindFlags = 0;
    stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> stageTex;
    if (FAILED(eng.m_device->CreateTexture2D(&stageDesc, nullptr, &stageTex))) { eng.Shutdown(); return false; }

    const float dt = 1.0f / 60.0f;
    float targetT = std::max(0.10f, simDurationSec);
    float t = 0.0f;
    while (t + dt < targetT) {
        eng.ActiveScene()->StepSimulation(dt);
        t += dt;
    }
    eng.ActiveScene()->UpdateAndRender(outRtv.Get(), width, height, dt, targetT);

    eng.m_context->CopyResource(stageTex.Get(), outTex.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    bool saved = false;
    if (SUCCEEDED(eng.m_context->Map(stageTex.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        saved = SaveRgba8ToPngWIC(outPngPath, width, height,
                                  static_cast<const uint8_t*>(mapped.pData), mapped.RowPitch, true);
        eng.m_context->Unmap(stageTex.Get(), 0);
    }

    eng.Shutdown();
    return saved;
}

bool SuiteEngine::RunSwitchAllSelfTest(uint32_t width, uint32_t height, const std::wstring& exeDir) {
    TaskbarMetrics tb{};
    tb.bottomFrac = std::clamp(48.0f / static_cast<float>(std::max<uint32_t>(1, height)), 0.02f, 0.065f);
    tb.signedOffsetNdc = tb.bottomFrac;

    SuiteEngine eng;
    if (!eng.Init(nullptr, width, height, exeDir, PresentMode::HwndFlip, 1.0f, true, tb)) return false;

    D3D11_TEXTURE2D_DESC outDesc{};
    outDesc.Width = width;
    outDesc.Height = height;
    outDesc.MipLevels = 1;
    outDesc.ArraySize = 1;
    outDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    outDesc.SampleDesc.Count = 1;
    outDesc.Usage = D3D11_USAGE_DEFAULT;
    outDesc.BindFlags = D3D11_BIND_RENDER_TARGET;

    ComPtr<ID3D11Texture2D> outTex;
    ComPtr<ID3D11RenderTargetView> outRtv;
    if (FAILED(eng.m_device->CreateTexture2D(&outDesc, nullptr, &outTex))) { eng.Shutdown(); return false; }
    if (FAILED(eng.m_device->CreateRenderTargetView(outTex.Get(), nullptr, &outRtv))) { eng.Shutdown(); return false; }

    auto scenes = GetAvailableSceneIds();
    if (scenes.empty()) { eng.Shutdown(); return false; }

    // Switch through every compiled scene TWICE inside the same shared device!
    for (int pass = 0; pass < 2; ++pass) {
        for (SceneId sid : scenes) {
            auto probe = CreateSceneById(sid);
            if (!probe) { eng.Shutdown(); return false; }
            SceneParams defParams = MakeDefaultParams(probe->Descriptor());
            probe.reset();

            if (!eng.SwitchScene(sid, defParams, true)) {
                eng.Shutdown();
                return false;
            }
            for (int f = 0; f < 5; ++f) {
                eng.ActiveScene()->UpdateAndRender(outRtv.Get(), width, height, 1.0f / 60.0f, f * (1.0f / 60.0f));
            }
            eng.m_context->Flush();
        }
    }

    eng.Shutdown();
    Logger::Info(L"RunSwitchAllSelfTest PASSED (" + std::to_wstring(scenes.size()) + L" scenes x 2 passes).");
    return true;
}

bool SuiteEngine::RunGpuBenchAll(uint32_t width, uint32_t height,
                                 const std::wstring& exeDir,
                                 int warmupFrames,
                                 int measureFrames,
                                 bool filterSingle,
                                 SceneId filterScene,
                                 const std::vector<std::wstring>& extraArgs) {
    width = std::max<uint32_t>(1, width);
    height = std::max<uint32_t>(1, height);
    warmupFrames = std::max(1, warmupFrames);
    measureFrames = std::max(5, measureFrames);

    // Emit every line to both Logger (live_wallpaper_suite.log) and stdout/console
    HANDLE hStdOut = GetStdHandle(STD_OUTPUT_HANDLE);
    bool attachedConsole = false;
    if (!hStdOut || hStdOut == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            attachedConsole = true;
            hStdOut = GetStdHandle(STD_OUTPUT_HANDLE);
        }
    }
    auto emitLine = [&](const std::wstring& line) {
        Logger::Info(line);
        if (hStdOut && hStdOut != INVALID_HANDLE_VALUE) {
            std::string utf8 = WideToUtf8(line) + "\r\n";
            DWORD written = 0;
            WriteFile(hStdOut, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
        }
    };

    TaskbarMetrics tb{};
    tb.bottomFrac = std::clamp(48.0f / static_cast<float>(height), 0.02f, 0.065f);
    tb.signedOffsetNdc = tb.bottomFrac;

    SuiteEngine eng;
    if (!eng.Init(nullptr, width, height, exeDir, PresentMode::HwndFlip, 1.0f, true, tb)) {
        emitLine(L"ERROR: RunGpuBenchAll failed to initialize D3D11 device.");
        if (attachedConsole) FreeConsole();
        return false;
    }

    // Query active GPU adapter name for self-documenting benchmark output
    std::wstring adapterName = L"Unknown GPU";
    {
        ComPtr<IDXGIDevice> dxgiDev;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc{};
        if (SUCCEEDED(eng.m_device.As(&dxgiDev)) && dxgiDev &&
            SUCCEEDED(dxgiDev->GetAdapter(&adapter)) && adapter &&
            SUCCEEDED(adapter->GetDesc(&desc))) {
            adapterName = desc.Description;
        }
    }

    D3D11_TEXTURE2D_DESC outDesc{};
    outDesc.Width = width;
    outDesc.Height = height;
    outDesc.MipLevels = 1;
    outDesc.ArraySize = 1;
    outDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    outDesc.SampleDesc.Count = 1;
    outDesc.Usage = D3D11_USAGE_DEFAULT;
    outDesc.BindFlags = D3D11_BIND_RENDER_TARGET;

    ComPtr<ID3D11Texture2D> outTex;
    ComPtr<ID3D11RenderTargetView> outRtv;
    if (FAILED(eng.m_device->CreateTexture2D(&outDesc, nullptr, &outTex)) ||
        FAILED(eng.m_device->CreateRenderTargetView(outTex.Get(), nullptr, &outRtv))) {
        emitLine(L"ERROR: RunGpuBenchAll failed to create offscreen RGBA8 target.");
        eng.Shutdown();
        if (attachedConsole) FreeConsole();
        return false;
    }

    constexpr int RING_SIZE = 4;
    struct QuerySlot {
        ComPtr<ID3D11Query> disjoint;
        ComPtr<ID3D11Query> tsBegin;
        ComPtr<ID3D11Query> tsEnd;
        bool inFlight = false;
    };
    std::array<QuerySlot, RING_SIZE> ring{};
    D3D11_QUERY_DESC qDisjDesc{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
    D3D11_QUERY_DESC qTsDesc{ D3D11_QUERY_TIMESTAMP, 0 };
    D3D11_QUERY_DESC qEvDesc{ D3D11_QUERY_EVENT, 0 };
    ComPtr<ID3D11Query> warmupFence;
    if (FAILED(eng.m_device->CreateQuery(&qEvDesc, &warmupFence))) {
        eng.Shutdown();
        if (attachedConsole) FreeConsole();
        return false;
    }
    for (int i = 0; i < RING_SIZE; ++i) {
        if (FAILED(eng.m_device->CreateQuery(&qDisjDesc, &ring[i].disjoint)) ||
            FAILED(eng.m_device->CreateQuery(&qTsDesc, &ring[i].tsBegin)) ||
            FAILED(eng.m_device->CreateQuery(&qTsDesc, &ring[i].tsEnd))) {
            emitLine(L"ERROR: RunGpuBenchAll failed to create D3D11 timestamp queries.");
            eng.Shutdown();
            if (attachedConsole) FreeConsole();
            return false;
        }
    }

    auto waitGetData = [&](ID3D11Query* q, void* dst, UINT size) -> bool {
        for (int spin = 0; spin < 200000; ++spin) {
            HRESULT hr = eng.m_context->GetData(q, dst, size, 0);
            if (hr == S_OK) return true;
            if (hr != S_FALSE) return false;
            if ((spin & 63) == 63) Sleep(0);
        }
        return false;
    };

    auto resolveSlot = [&](int idx, std::vector<double>& samplesMs) {
        auto& slot = ring[idx];
        if (!slot.inFlight) return;
        slot.inFlight = false;

        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disj{};
        if (!waitGetData(slot.disjoint.Get(), &disj, sizeof(disj))) return;
        if (disj.Disjoint || disj.Frequency == 0) return;

        UINT64 t0 = 0, t1 = 0;
        if (!waitGetData(slot.tsBegin.Get(), &t0, sizeof(t0))) return;
        if (!waitGetData(slot.tsEnd.Get(), &t1, sizeof(t1))) return;
        if (t1 >= t0) {
            double ms = static_cast<double>(t1 - t0) * 1000.0 / static_cast<double>(disj.Frequency);
            samplesMs.push_back(ms);
        }
    };

    std::vector<SceneId> scenes;
    if (filterSingle) {
        if (IsSceneAvailable(filterScene)) scenes.push_back(filterScene);
    } else {
        scenes = GetAvailableSceneIds();
    }
    if (scenes.empty()) {
        emitLine(L"ERROR: No matching scene available for GPU benchmark.");
        eng.Shutdown();
        if (attachedConsole) FreeConsole();
        return false;
    }

    constexpr double TARGET_MS = 0.60;
    wchar_t hdr[256]{};
    swprintf_s(hdr, L"=== LiveWallpaperSuite GPU Benchmark (%ux%u, warmup=%d, frames=%d, target=%.2f ms) ===",
               width, height, warmupFrames, measureFrames, TARGET_MS);
    emitLine(hdr);
    emitLine(L"GPU: " + adapterName);
    emitLine(L"scene              |  min_ms | median_ms |  avg_ms |  p95_ms | status");
    emitLine(L"-------------------+---------+-----------+---------+---------+-------");

    const float dt = 1.0f / 60.0f;
    bool allOk = true;
    int passCount = 0;

    for (SceneId sid : scenes) {
        auto probe = CreateSceneById(sid);
        if (!probe) { allOk = false; continue; }
        SceneParams params = MakeDefaultParams(probe->Descriptor());
        if (!extraArgs.empty()) {
            probe->HandlePreviewArgs(extraArgs, params);
        }
        probe.reset();

        if (!eng.SwitchScene(sid, params, true)) {
            emitLine(L"ERROR: SwitchScene failed for " + Utf8ToWide(SceneIdToKey(sid)));
            allOk = false;
            continue;
        }
        if (!extraArgs.empty()) {
            eng.ActiveScene()->HandlePreviewArgs(extraArgs, params);
            eng.ActiveScene()->ApplyParams(params, true);
        }

        // Warmup frames so static caches (riverbed DoF, mountain 3-MRT, sky caches) bake cleanly
        float elapsed = 0.0f;
        for (int f = 0; f < warmupFrames; ++f) {
            eng.ActiveScene()->UpdateAndRender(outRtv.Get(), width, height, dt, elapsed);
            elapsed += dt;
        }
        eng.m_context->End(warmupFence.Get());
        eng.m_context->Flush();
        BOOL fenceDone = FALSE;
        waitGetData(warmupFence.Get(), &fenceDone, sizeof(fenceDone));

        for (auto& s : ring) s.inFlight = false;

        std::vector<double> samplesMs;
        samplesMs.reserve(static_cast<size_t>(measureFrames));

        for (int f = 0; f < measureFrames; ++f) {
            int slotIdx = f % RING_SIZE;
            if (ring[slotIdx].inFlight) {
                resolveSlot(slotIdx, samplesMs);
            }
            eng.m_context->Begin(ring[slotIdx].disjoint.Get());
            eng.m_context->End(ring[slotIdx].tsBegin.Get());
            eng.ActiveScene()->UpdateAndRender(outRtv.Get(), width, height, dt, elapsed);
            eng.m_context->End(ring[slotIdx].tsEnd.Get());
            eng.m_context->End(ring[slotIdx].disjoint.Get());
            ring[slotIdx].inFlight = true;
            elapsed += dt;
        }

        // Flush and resolve all remaining in-flight queries
        eng.m_context->Flush();
        for (int i = 0; i < RING_SIZE; ++i) {
            resolveSlot((measureFrames + i) % RING_SIZE, samplesMs);
        }

        std::wstring keyW = Utf8ToWide(SceneIdToKey(sid));
        if (samplesMs.empty()) {
            emitLine(keyW + L" | ERROR: no valid GPU timestamp samples");
            allOk = false;
            continue;
        }

        std::sort(samplesMs.begin(), samplesMs.end());
        const size_t n = samplesMs.size();
        const double minMs = samplesMs.front();
        const double medMs = (n % 2 == 1)
            ? samplesMs[n / 2]
            : 0.5 * (samplesMs[n / 2 - 1] + samplesMs[n / 2]);
        const double avgMs = std::accumulate(samplesMs.begin(), samplesMs.end(), 0.0) / static_cast<double>(n);
        const size_t p95Idx = std::min(n - 1, static_cast<size_t>(std::ceil(0.95 * static_cast<double>(n))) - 1);
        const double p95Ms = samplesMs[p95Idx];
        const bool pass = (medMs <= TARGET_MS);
        if (pass) ++passCount;

        wchar_t row[256]{};
        swprintf_s(row, L"%-18s | %7.3f |   %7.3f | %7.3f | %7.3f | %s",
                   keyW.c_str(), minMs, medMs, avgMs, p95Ms, pass ? L"PASS" : L"OVER");
        emitLine(row);
    }

    wchar_t summary[160]{};
    swprintf_s(summary, L"=== Summary: %d/%zu scenes <= %.2f ms ===", passCount, scenes.size(), TARGET_MS);
    emitLine(summary);

    eng.Shutdown();
    if (attachedConsole) FreeConsole();
    return allOk;
}

} // namespace suite

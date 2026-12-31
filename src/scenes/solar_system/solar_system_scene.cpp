// scenes/solar_system/solar_system_scene.cpp
// Ported 3D Procedural HDR Solar System plugin scene for LiveWallpaperSuite:
//   - Boiling HDR Sun + volumetric corona + half-res separable Gaussian bloom
//   - All 8 planets + Earth's Moon with 3D seamless procedural shaders
//   - Saturn's Cassini/Encke rings with mutual planet-ring analytical shadows
//   - Uranus's 97.8 deg tilted faint ring + 2,200 GPU-instanced asteroids + zodiacal belt dust
//   - Smart multi-aspect framing (32:9, 16:9, 9:16) + taskbar & perspective vertical lens shift
//   - Time Speed (50% 1.0x center detent) / Star Density sliders + Orbit Lines & Uniform Speed toggles
//   - Sun-drag perspective orbiting (shortest-arc yaw damping) + scroll zoom (Ctrl+Scroll safe)
//   - Upgraded to build-time FXC /O3 .cso precompilation!

#include "core/d3d_utils.h"
#include "core/desktop_host.h"
#include "core/wallpaper_scene.h"
#include "scenes/scene_registry.h"
#include "scenes/solar_system/resources.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

constexpr float SUN_RADIUS        = 1.55f;
constexpr float NEPTUNE_ORBIT_R   = 23.20f;
constexpr float SYSTEM_FIT_R      = 24.45f;
constexpr float CAM_FOV_Y         = 0.68f;

constexpr float CAM_DEFAULT_YAW   = 0.36f;
constexpr float CAM_DEFAULT_PITCH = 0.54f;
constexpr float CAM_DEFAULT_ZOOM  = 1.00f;
constexpr float MIN_PITCH         = -1.40f;
constexpr float MAX_PITCH         =  1.40f;
constexpr float MIN_ZOOM          =  0.14f;
constexpr float MAX_ZOOM          =  1.85f;

constexpr uint32_t ASTEROID_COUNT = 2200;

struct alignas(16) FrameCBData {
    float vp[16];
    float invVp[16];
    float eyePosTime[4];
    float camRight[4];
    float camUp[4];
    float resParams[4];
    float simParams[4];
};

struct alignas(16) ObjectCBData {
    float model[16];
    float planetInfo[4];
    float extraA[4];
    float extraB[4];
};

struct SphereVertex {
    float pos[3];
    float norm[3];
};

struct RingVertex {
    float pos[3];
    float uv[2];
};

struct AsteroidInstance {
    float orbitData[4]; // orbitRad, baseAngle, omegaAccurate, omegaUniform
    float shapeData[4]; // yOffset, scale, spinSpeed, seed
    float axisData[4];  // spinAxisXYZ, tintShade
};

struct PlanetBody {
    int id = 0;
    int parentIdx = -1;
    float orbitRadius = 1.0f;
    float radius = 0.2f;
    float accuratePeriodDays = 365.26f;
    float uniformPeriodSec = 42.0f;
    float axialTiltRad = 0.0f;
    float orbitTiltRad = 0.0f;
    float spinSpeed = 0.5f;
    double orbitAngle = 0.0;
    double spinAngle = 0.0;
    float orbitColor[3] = {0.6f, 0.7f, 0.9f};
    bool hasRing = false;
    float ringInner = 0.0f;
    float ringOuter = 0.0f;
    float worldPos[3] = {0.0f, 0.0f, 0.0f};
};

struct SunCircle {
    float u = 0.5f;
    float v = 0.5f;
    float rU = 0.04f;
    float rV = 0.05f;
    bool valid = false;
};

struct Mulberry32 {
    uint32_t a;
    explicit Mulberry32(uint32_t seed) : a(seed) {}
    float Next() {
        a += 0x6D2B79F5u;
        uint32_t t = (a ^ (a >> 15)) * (1u | a);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return static_cast<float>(t ^ (t >> 14)) / 4294967296.0f;
    }
};

float TimeSpeedSliderToMultiplier(float t) {
    float c = Clamp01(t);
    if (c <= 0.5f) {
        return 0.1f * std::pow(10.0f, c / 0.5f);
    }
    return std::pow(60.0f, (c - 0.5f) / 0.5f);
}

float WrapAngle(float a) {
    while (a >  kPi) a -= kTwoPi;
    while (a < -kPi) a += kTwoPi;
    return a;
}

std::wstring ToLowerW(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return s;
}

std::array<float, 16> MatTranslate(float x, float y, float z) {
    auto m = MatIdentity();
    m[12] = x; m[13] = y; m[14] = z;
    return m;
}

std::array<float, 16> MatScale(float sx, float sy, float sz) {
    std::array<float, 16> m{};
    m[0] = sx; m[5] = sy; m[10] = sz; m[15] = 1.0f;
    return m;
}

std::array<float, 16> MatRotateX(float a) {
    auto m = MatIdentity();
    float c = std::cos(a), s = std::sin(a);
    m[5] = c;  m[9]  = -s;
    m[6] = s;  m[10] =  c;
    return m;
}

std::array<float, 16> MatRotateY(float a) {
    auto m = MatIdentity();
    float c = std::cos(a), s = std::sin(a);
    m[0] =  c; m[8]  = s;
    m[2] = -s; m[10] = c;
    return m;
}

std::array<float, 16> MatRotateZ(float a) {
    auto m = MatIdentity();
    float c = std::cos(a), s = std::sin(a);
    m[0] = c; m[4] = -s;
    m[1] = s; m[5] =  c;
    return m;
}

SceneDescriptor BuildSolarSystemDescriptor() {
    SceneDescriptor d{};
    d.id              = SceneId::SolarSystem;
    d.key             = "solar_system";
    d.shortLabel      = L"Solar System";
    d.displayName     = L"Solar System";
    d.interactionHint = L"Drag the Sun to orbit • Scroll to zoom";

    d.controls.push_back(ControlSpec::MakeSlider(
        "TimeSpeed", L"Time Speed", 0.50f, true, 0, {},
        [](float v, const SceneParams& p) -> std::wstring {
            float mult = TimeSpeedSliderToMultiplier(v);
            bool uniform = p.GetBool("UniformSpeed", false);
            wchar_t buf[32]{};
            if (!uniform) {
                if (std::fabs(mult - 1.0f) < 0.02f) wcscpy_s(buf, L"1.0x (1 d/s)");
                else if (mult < 10.0f) swprintf_s(buf, L"%.1fx (%.1f d/s)", mult, mult);
                else swprintf_s(buf, L"%.0fx (%.0f d/s)", mult, mult);
            } else {
                if (mult < 10.0f) swprintf_s(buf, L"%.1fx", mult);
                else swprintf_s(buf, L"%.0fx", mult);
            }
            return buf;
        }));

    d.controls.push_back(ControlSpec::MakeSlider(
        "StarDensity", L"Star Density", 0.65f, false, 0, {},
        [](float v, const SceneParams&) -> std::wstring {
            if (v < 0.01f) return L"Off";
            wchar_t buf[24]{};
            swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(v * 100.0f)));
            return buf;
        }));

    d.controls.push_back(ControlSpec::MakeToggle(
        "ShowOrbits", L"Orbit Lines", true,
        L"On • planetary & lunar orbital trails",
        L"Off • clean deep-space view",
        {}, 1, false));

    d.controls.push_back(ControlSpec::MakeToggle(
        "UniformSpeed", L"Uniform Speed", false,
        L"On • outer gas giants visibly orbit",
        L"Off • ratio-accurate (1 s = 1 Earth day)",
        {}, 1, false));

    d.hiddenKeys = {
        {"CamYaw",   CAM_DEFAULT_YAW},
        {"CamPitch", CAM_DEFAULT_PITCH},
        {"CamZoom",  CAM_DEFAULT_ZOOM},
    };
    return d;
}

class SolarSystemScene final : public IWallpaperScene {
public:
    SolarSystemScene() : m_desc(BuildSolarSystemDescriptor()) {}
    ~SolarSystemScene() override { Shutdown(); }

    const SceneDescriptor& Descriptor() const override { return m_desc; }

    bool Init(const SceneInitContext& ctx, const SceneParams& initialParams) override {
        Shutdown();
        m_device = ctx.device;
        m_context = ctx.context;
        m_width = std::max<uint32_t>(1, ctx.width);
        m_height = std::max<uint32_t>(1, ctx.height);
        m_renderScale = std::clamp(ctx.renderScale, 0.25f, 1.0f);
        m_taskbarOffsetNdc = std::clamp(ctx.taskbarOffsetNdc, -0.15f, 0.15f);
        m_shaderDir = ctx.shaderDir;

        ApplyParams(initialParams, true);
        m_curYaw   = m_targetYaw;
        m_curPitch = m_targetPitch;
        m_curZoom  = m_targetZoom;

        if (!CreateStatesAndBuffers()) return false;
        if (!CreateOffscreenTargets()) return false;
        if (!LoadShaders(false)) return false;
        if (!BuildSceneMeshes()) return false;
        InitSolarSystemBodies();
        UpdateSimulation(0.0f, true);

        // Initialize Sun hit-circle immediately so Sun-drag works even before frame 1
        std::array<float, 16> vp{}, invVp{};
        float eye[3]{}, cr[3]{}, cu[3]{};
        float asp = 1.0f, fov = CAM_FOV_Y;
        ComputeCamera(m_width, m_height, vp, invVp, eye, cr, cu, asp, fov);
        return true;
    }

    bool Resize(uint32_t width, uint32_t height, float /*taskbarBottomFrac*/, float taskbarOffsetNdc) override {
        m_taskbarOffsetNdc = std::clamp(taskbarOffsetNdc, -0.15f, 0.15f);
        if (width == 0 || height == 0) return true;
        if (width == m_width && height == m_height && m_sceneHdrTex) return true;
        m_width = width;
        m_height = height;
        return CreateOffscreenTargets();
    }

    bool ReloadShaders() override {
        return LoadShaders(true);
    }

    void ApplyParams(const SceneParams& params, bool /*audioSystemPaused*/) override {
        m_timeSpeed    = Clamp01(params.Get("TimeSpeed", 0.50f));
        m_starDensity  = Clamp01(params.Get("StarDensity", 0.65f));
        m_showOrbits   = params.GetBool("ShowOrbits", true);
        m_uniformSpeed = params.GetBool("UniformSpeed", false);

        m_targetYaw   = WrapAngle(params.Get("CamYaw", m_targetYaw));
        m_targetPitch = std::clamp(params.Get("CamPitch", m_targetPitch), MIN_PITCH, MAX_PITCH);
        m_targetZoom  = std::clamp(params.Get("CamZoom", m_targetZoom), MIN_ZOOM, MAX_ZOOM);
    }

    void OnReset(SceneParams& params) override {
        params = MakeDefaultParams(m_desc);
        ApplyParams(params, false);
    }

    void StepSimulation(float dtSec) override {
        UpdateSimulation(dtSec, true);
    }

    void UpdateAndRender(ID3D11RenderTargetView* backBufferRtv,
                         uint32_t outW, uint32_t outH,
                         float dtSec, float elapsedSec) override {
        if (!m_context || !backBufferRtv || !m_vsSky) return;
        if (m_benchGpu) {
            m_benchGpu = false;
            RunGpuTimestampBenchmark(backBufferRtv, outW, outH, elapsedSec);
        }
        UpdateSimulation(dtSec, false);
        RenderPasses(backBufferRtv, outW, outH, elapsedSec);
    }

    void Shutdown() override {
        if (m_context) {
            ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
            m_context->PSSetShaderResources(0, 2, nullSrvs);
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
        }
        m_orbitLineVb.Reset();
        m_asteroidInstVb.Reset();
        m_asteroidMesh.Reset();
        m_beltDustMesh.Reset();
        m_uranusRingMesh.Reset();
        m_saturnRingMesh.Reset();
        m_sphereMesh.Reset();
        m_samplerLinear.Reset();
        m_bsAdditive.Reset();
        m_bsAlpha.Reset();
        m_dssNoDepth.Reset();
        m_dssReadOnly.Reset();
        m_dssDefault.Reset();
        m_rsLines.Reset();
        m_rsNoCull.Reset();
        m_rsCullBack.Reset();
        m_cbObject.Reset();
        m_cbFrame.Reset();
        m_ilAsteroid.Reset(); m_ilRing.Reset(); m_ilSphere.Reset();
        m_psComposite.Reset(); m_psBlur.Reset(); m_psBrightPass.Reset();
        m_psOrbit.Reset(); m_psBeltDust.Reset(); m_psAsteroid.Reset();
        m_psRing.Reset(); m_psPlanet.Reset(); m_psCorona.Reset(); m_psSun.Reset(); m_psSky.Reset();
        m_vsPost.Reset(); m_vsOrbit.Reset(); m_vsBeltDust.Reset(); m_vsAsteroid.Reset();
        m_vsRing.Reset(); m_vsPlanet.Reset(); m_vsCorona.Reset(); m_vsSun.Reset(); m_vsSky.Reset();
        m_bloomSrvB.Reset(); m_bloomRtvB.Reset(); m_bloomTexB.Reset();
        m_bloomSrvA.Reset(); m_bloomRtvA.Reset(); m_bloomTexA.Reset();
        m_skyCacheSrv.Reset(); m_skyCacheRtv.Reset(); m_skyCacheTex.Reset();
        m_skyCacheDirty = true;
        m_sceneDepthSrv.Reset(); m_sceneDsv.Reset(); m_sceneDepthTex.Reset();
        m_sceneHdrSrv.Reset(); m_sceneHdrRtv.Reset(); m_sceneHdrTex.Reset();
        {
            std::lock_guard<std::mutex> lock(m_sunMutex);
            m_sunCircle.valid = false;
        }
        m_bodies.clear();
        m_context = nullptr;
        m_device = nullptr;
    }

    bool HitTestSwallowDrag(float u, float v, int screenW, int screenH) const override {
        std::lock_guard<std::mutex> lock(m_sunMutex);
        if (!m_sunCircle.valid || screenW <= 0 || screenH <= 0) return false;
        float minRU = 36.0f / static_cast<float>(screenW);
        float minRV = 36.0f / static_cast<float>(screenH);
        float rU = std::max(m_sunCircle.rU, minRU);
        float rV = std::max(m_sunCircle.rV, minRV);
        float dx = (u - m_sunCircle.u) / rU;
        float dy = (v - m_sunCircle.v) / rV;
        return (dx * dx + dy * dy) <= 1.0f;
    }

    bool WantsWheel() const override { return true; }

    void OnDesktopInput(const DesktopInputEvent& ev, SceneParams& params, bool& outParamsDirty) override {
        if (ev.type == DesktopInputType::DragMove) {
            float normScale = 1.0f / std::max(400.0f, static_cast<float>(std::min(m_width, m_height)));
            m_targetYaw   = WrapAngle(m_targetYaw - static_cast<float>(ev.dxPx) * normScale * 3.1f);
            m_targetPitch = std::clamp(m_targetPitch + static_cast<float>(ev.dyPx) * normScale * 2.6f, MIN_PITCH, MAX_PITCH);
            params.Set("CamYaw", m_targetYaw);
            params.Set("CamPitch", m_targetPitch);
        } else if (ev.type == DesktopInputType::DragEnd) {
            params.Set("CamYaw", m_targetYaw);
            params.Set("CamPitch", m_targetPitch);
            outParamsDirty = true;
        } else if (ev.type == DesktopInputType::Wheel) {
            float notches = static_cast<float>(ev.wheelDelta) / 120.0f;
            m_targetZoom = std::clamp(m_targetZoom * std::pow(0.86f, notches), MIN_ZOOM, MAX_ZOOM);
            params.Set("CamZoom", m_targetZoom);
            outParamsDirty = true;
        }
    }

    void HandlePreviewArgs(const std::vector<std::wstring>& args, SceneParams& params) override {
        for (const auto& raw : args) {
            std::wstring arg = ToLowerW(raw);
            if (arg.rfind(L"--speed=", 0) == 0) {
                params.Set("TimeSpeed", Clamp01(static_cast<float>(_wtof(arg.substr(8).c_str()))));
            } else if (arg.rfind(L"--stars=", 0) == 0) {
                params.Set("StarDensity", Clamp01(static_cast<float>(_wtof(arg.substr(8).c_str()))));
            } else if (arg == L"--orbits=off") {
                params.Set("ShowOrbits", 0.0f);
            } else if (arg == L"--orbits=on") {
                params.Set("ShowOrbits", 1.0f);
            } else if (arg == L"--uniform=on") {
                params.Set("UniformSpeed", 1.0f);
            } else if (arg == L"--uniform=off") {
                params.Set("UniformSpeed", 0.0f);
            } else if (arg.rfind(L"--yaw=", 0) == 0) {
                params.Set("CamYaw", WrapAngle(static_cast<float>(_wtof(arg.substr(6).c_str()))));
            } else if (arg.rfind(L"--pitch=", 0) == 0) {
                params.Set("CamPitch", std::clamp(static_cast<float>(_wtof(arg.substr(8).c_str())), MIN_PITCH, MAX_PITCH));
            } else if (arg.rfind(L"--zoom=", 0) == 0) {
                params.Set("CamZoom", std::clamp(static_cast<float>(_wtof(arg.substr(7).c_str())), MIN_ZOOM, MAX_ZOOM));
            } else if (arg == L"--bench-gpu") {
                m_benchGpu = true;
            }
        }
        ApplyParams(params, true);
        m_curYaw   = m_targetYaw;
        m_curPitch = m_targetPitch;
        m_curZoom  = m_targetZoom;
    }

private:
    bool CreateStatesAndBuffers() {
        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

        cbDesc.ByteWidth = sizeof(FrameCBData);
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_cbFrame))) return false;

        cbDesc.ByteWidth = sizeof(ObjectCBData);
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_cbObject))) return false;

        D3D11_RASTERIZER_DESC rsBack{};
        rsBack.FillMode = D3D11_FILL_SOLID;
        rsBack.CullMode = D3D11_CULL_BACK;
        rsBack.FrontCounterClockwise = TRUE;
        rsBack.DepthClipEnable = TRUE;
        if (FAILED(m_device->CreateRasterizerState(&rsBack, &m_rsCullBack))) return false;

        D3D11_RASTERIZER_DESC rsNone{};
        rsNone.FillMode = D3D11_FILL_SOLID;
        rsNone.CullMode = D3D11_CULL_NONE;
        rsNone.DepthClipEnable = TRUE;
        if (FAILED(m_device->CreateRasterizerState(&rsNone, &m_rsNoCull))) return false;

        D3D11_RASTERIZER_DESC rsLines{};
        rsLines.FillMode = D3D11_FILL_SOLID;
        rsLines.CullMode = D3D11_CULL_NONE;
        rsLines.DepthClipEnable = TRUE;
        rsLines.AntialiasedLineEnable = TRUE;
        if (FAILED(m_device->CreateRasterizerState(&rsLines, &m_rsLines))) return false;

        D3D11_DEPTH_STENCIL_DESC dsDefault{};
        dsDefault.DepthEnable = TRUE;
        dsDefault.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dsDefault.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(m_device->CreateDepthStencilState(&dsDefault, &m_dssDefault))) return false;

        D3D11_DEPTH_STENCIL_DESC dsRead{};
        dsRead.DepthEnable = TRUE;
        dsRead.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dsRead.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(m_device->CreateDepthStencilState(&dsRead, &m_dssReadOnly))) return false;

        D3D11_DEPTH_STENCIL_DESC dsOff{};
        dsOff.DepthEnable = FALSE;
        dsOff.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        if (FAILED(m_device->CreateDepthStencilState(&dsOff, &m_dssNoDepth))) return false;

        D3D11_BLEND_DESC bsAlpha{};
        bsAlpha.RenderTarget[0].BlendEnable = TRUE;
        bsAlpha.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bsAlpha.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bsAlpha.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bsAlpha.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bsAlpha.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bsAlpha.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bsAlpha.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(m_device->CreateBlendState(&bsAlpha, &m_bsAlpha))) return false;

        D3D11_BLEND_DESC bsAdd{};
        bsAdd.RenderTarget[0].BlendEnable = TRUE;
        bsAdd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bsAdd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        bsAdd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bsAdd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bsAdd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        bsAdd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bsAdd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(m_device->CreateBlendState(&bsAdd, &m_bsAdditive))) return false;

        D3D11_SAMPLER_DESC sampDesc{};
        sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(m_device->CreateSamplerState(&sampDesc, &m_samplerLinear))) return false;

        return true;
    }

    bool CreateOffscreenTargets() {
        m_sceneHdrSrv.Reset();   m_sceneHdrRtv.Reset();   m_sceneHdrTex.Reset();
        m_skyCacheSrv.Reset();   m_skyCacheRtv.Reset();   m_skyCacheTex.Reset();
        m_sceneDepthSrv.Reset(); m_sceneDsv.Reset();      m_sceneDepthTex.Reset();
        m_bloomSrvA.Reset();     m_bloomRtvA.Reset();     m_bloomTexA.Reset();
        m_bloomSrvB.Reset();     m_bloomRtvB.Reset();     m_bloomTexB.Reset();
        m_skyCacheDirty = true;

        m_sceneWidth  = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_width * m_renderScale)));
        m_sceneHeight = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_height * m_renderScale)));
        m_bloomWidth  = std::max<uint32_t>(1, m_sceneWidth / 2);
        m_bloomHeight = std::max<uint32_t>(1, m_sceneHeight / 2);

        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_sceneHdrTex, m_sceneHdrRtv, m_sceneHdrSrv)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_skyCacheTex, m_skyCacheRtv, m_skyCacheSrv)) return false;
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_bloomTexA,   m_bloomRtvA,   m_bloomSrvA))   return false;
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_bloomTexB,   m_bloomRtvB,   m_bloomSrvB))   return false;
        if (!CreateDepthTarget(m_device, m_sceneWidth, m_sceneHeight, m_sceneDepthTex, m_sceneDsv, m_sceneDepthSrv)) return false;
        return true;
    }

    bool LoadShaders(bool forceRecompile) {
        auto p = [&](const wchar_t* name) { return m_shaderDir + L"\\" + name; };

        ComPtr<ID3D11VertexShader> vsSky, vsSun, vsCorona, vsPlanet, vsRing, vsAst, vsDust, vsOrbit, vsPost;
        ComPtr<ID3D11PixelShader>  psSky, psSun, psCorona, psPlanet, psRing, psAst, psDust, psOrbit, psBright, psBlur, psComp;
        ShaderBytes bPlanet, bRing, bAst;

        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_VS_SKY,      p(L"sky.hlsl"),      IDR_SOLAR_HLSL_SKY,      IDR_SOLAR_HLSL_COMMON, "sky.hlsl",      "VSMain",       vsSky))    return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_SKY,      p(L"sky.hlsl"),      IDR_SOLAR_HLSL_SKY,      IDR_SOLAR_HLSL_COMMON, "sky.hlsl",      "PSMain",       psSky))    return false;

        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_VS_SUN,      p(L"sun.hlsl"),      IDR_SOLAR_HLSL_SUN,      IDR_SOLAR_HLSL_COMMON, "sun.hlsl",      "VSSun",        vsSun))    return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_SUN,      p(L"sun.hlsl"),      IDR_SOLAR_HLSL_SUN,      IDR_SOLAR_HLSL_COMMON, "sun.hlsl",      "PSSun",        psSun))    return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_VS_CORONA,   p(L"sun.hlsl"),      IDR_SOLAR_HLSL_SUN,      IDR_SOLAR_HLSL_COMMON, "sun.hlsl",      "VSCorona",     vsCorona)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_CORONA,   p(L"sun.hlsl"),      IDR_SOLAR_HLSL_SUN,      IDR_SOLAR_HLSL_COMMON, "sun.hlsl",      "PSCorona",     psCorona)) return false;

        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_VS_PLANET,   p(L"planet.hlsl"),   IDR_SOLAR_HLSL_PLANET,   IDR_SOLAR_HLSL_COMMON, "planet.hlsl",   "VSMain",       vsPlanet, &bPlanet)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_PLANET,   p(L"planet.hlsl"),   IDR_SOLAR_HLSL_PLANET,   IDR_SOLAR_HLSL_COMMON, "planet.hlsl",   "PSMain",       psPlanet)) return false;

        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_VS_RING,     p(L"ring.hlsl"),     IDR_SOLAR_HLSL_RING,     IDR_SOLAR_HLSL_COMMON, "ring.hlsl",     "VSMain",       vsRing,   &bRing)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_RING,     p(L"ring.hlsl"),     IDR_SOLAR_HLSL_RING,     IDR_SOLAR_HLSL_COMMON, "ring.hlsl",     "PSMain",       psRing))   return false;

        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_VS_ASTEROID, p(L"asteroid.hlsl"), IDR_SOLAR_HLSL_ASTEROID, IDR_SOLAR_HLSL_COMMON, "asteroid.hlsl", "VSAsteroid",   vsAst,    &bAst)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_ASTEROID, p(L"asteroid.hlsl"), IDR_SOLAR_HLSL_ASTEROID, IDR_SOLAR_HLSL_COMMON, "asteroid.hlsl", "PSAsteroid",   psAst))    return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_VS_BELTDUST, p(L"asteroid.hlsl"), IDR_SOLAR_HLSL_ASTEROID, IDR_SOLAR_HLSL_COMMON, "asteroid.hlsl", "VSBeltDust",   vsDust))   return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_BELTDUST, p(L"asteroid.hlsl"), IDR_SOLAR_HLSL_ASTEROID, IDR_SOLAR_HLSL_COMMON, "asteroid.hlsl", "PSBeltDust",   psDust))   return false;

        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_VS_ORBIT,    p(L"orbit.hlsl"),    IDR_SOLAR_HLSL_ORBIT,    IDR_SOLAR_HLSL_COMMON, "orbit.hlsl",    "VSMain",       vsOrbit))  return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_ORBIT,    p(L"orbit.hlsl"),    IDR_SOLAR_HLSL_ORBIT,    IDR_SOLAR_HLSL_COMMON, "orbit.hlsl",    "PSMain",       psOrbit))  return false;

        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_VS_POST,       p(L"post.hlsl"),   IDR_SOLAR_HLSL_POST,     IDR_SOLAR_HLSL_COMMON, "post.hlsl",     "VSMain",       vsPost))   return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_BRIGHTPASS, p(L"post.hlsl"),   IDR_SOLAR_HLSL_POST,     IDR_SOLAR_HLSL_COMMON, "post.hlsl",     "PSBrightPass", psBright)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_BLUR,       p(L"post.hlsl"),   IDR_SOLAR_HLSL_POST,     IDR_SOLAR_HLSL_COMMON, "post.hlsl",     "PSBlur",       psBlur))   return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_SOLAR_CSO_PS_COMPOSITE,  p(L"post.hlsl"),   IDR_SOLAR_HLSL_POST,     IDR_SOLAR_HLSL_COMMON, "post.hlsl",     "PSComposite",  psComp))   return false;

        ComPtr<ID3D11InputLayout> ilSphere, ilRing, ilAst;

        const D3D11_INPUT_ELEMENT_DESC sphereElems[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(m_device->CreateInputLayout(sphereElems, _countof(sphereElems), bPlanet.ptr, bPlanet.size, &ilSphere))) return false;

        const D3D11_INPUT_ELEMENT_DESC ringElems[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(m_device->CreateInputLayout(ringElems, _countof(ringElems), bRing.ptr, bRing.size, &ilRing))) return false;

        const D3D11_INPUT_ELEMENT_DESC astElems[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA,   0},
            {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D11_INPUT_PER_VERTEX_DATA,   0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1,  0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        };
        if (FAILED(m_device->CreateInputLayout(astElems, _countof(astElems), bAst.ptr, bAst.size, &ilAst))) return false;

        m_vsSky = std::move(vsSky); m_psSky = std::move(psSky);
        m_vsSun = std::move(vsSun); m_psSun = std::move(psSun);
        m_vsCorona = std::move(vsCorona); m_psCorona = std::move(psCorona);
        m_vsPlanet = std::move(vsPlanet); m_psPlanet = std::move(psPlanet);
        m_vsRing = std::move(vsRing); m_psRing = std::move(psRing);
        m_vsAsteroid = std::move(vsAst); m_psAsteroid = std::move(psAst);
        m_vsBeltDust = std::move(vsDust); m_psBeltDust = std::move(psDust);
        m_vsOrbit = std::move(vsOrbit); m_psOrbit = std::move(psOrbit);
        m_vsPost = std::move(vsPost); m_psBrightPass = std::move(psBright);
        m_psBlur = std::move(psBlur); m_psComposite = std::move(psComp);
        m_ilSphere = std::move(ilSphere); m_ilRing = std::move(ilRing); m_ilAsteroid = std::move(ilAst);
        m_skyCacheDirty = true;
        return true;
    }

    bool BuildSceneMeshes() {
        // 1. Smooth UV Unit Sphere (32 stacks x 48 slices — silky silhouettes, 2.25x fewer tris)
        {
            std::vector<SphereVertex> verts;
            std::vector<uint32_t> idx;
            const int stacks = 32, slices = 48;
            verts.reserve((stacks + 1) * (slices + 1));
            for (int i = 0; i <= stacks; ++i) {
                float phi = (static_cast<float>(i) / stacks) * kPi;
                float sp = std::sin(phi), cp = std::cos(phi);
                for (int j = 0; j <= slices; ++j) {
                    float th = (static_cast<float>(j) / slices) * kTwoPi;
                    float nx = sp * std::cos(th);
                    float ny = cp;
                    float nz = sp * std::sin(th);
                    verts.push_back({{nx, ny, nz}, {nx, ny, nz}});
                }
            }
            const uint32_t row = slices + 1;
            for (int i = 0; i < stacks; ++i) {
                for (int j = 0; j < slices; ++j) {
                    uint32_t a = i * row + j;
                    uint32_t b = a + 1;
                    uint32_t c = a + row;
                    uint32_t d = c + 1;
                    idx.insert(idx.end(), {a, b, c, b, d, c});
                }
            }
            if (!UploadGpuMesh(m_device, verts, idx, m_sphereMesh)) return false;
        }

        // 2. Annulus rings (Saturn, Uranus, Asteroid belt zodiacal dust)
        auto buildRing = [&](float rInner, float rOuter, int segs, GpuMesh& outMesh) -> bool {
            std::vector<RingVertex> verts;
            std::vector<uint32_t> idx;
            verts.reserve((segs + 1) * 2);
            for (int i = 0; i <= segs; ++i) {
                float f = static_cast<float>(i) / segs;
                float ang = f * kTwoPi;
                float ca = std::cos(ang), sa = std::sin(ang);
                verts.push_back({{ca * rInner, 0.0f, sa * rInner}, {0.0f, ang}});
                verts.push_back({{ca * rOuter, 0.0f, sa * rOuter}, {1.0f, ang}});
            }
            for (int i = 0; i < segs; ++i) {
                uint32_t a = i * 2;
                idx.insert(idx.end(), {a, a + 1, a + 3, a, a + 3, a + 2});
            }
            return UploadGpuMesh(m_device, verts, idx, outMesh);
        };

        if (!buildRing(1.04f, 1.98f, 128, m_saturnRingMesh)) return false;
        if (!buildRing(0.68f, 0.94f,  96, m_uranusRingMesh)) return false;
        if (!buildRing(8.10f, 10.20f, 128, m_beltDustMesh))  return false;

        // 3. Perturbed 8-Triangle Faceted Rocky Octahedron (2,200 x 8 = 17,600 tris — 17.5x fewer sub-pixel tris!)
        {
            const float pts[6][3] = {
                { 1.06f,  0.05f, -0.04f}, // 0: +X
                {-0.96f, -0.06f,  0.07f}, // 1: -X
                { 0.04f,  0.94f,  0.06f}, // 2: +Y
                {-0.05f, -1.04f, -0.05f}, // 3: -Y
                { 0.06f, -0.04f,  1.02f}, // 4: +Z
                {-0.07f,  0.06f, -0.95f}, // 5: -Z
            };
            const uint32_t faces[8][3] = {
                {2, 4, 0}, {2, 0, 5}, {2, 5, 1}, {2, 1, 4},
                {3, 0, 4}, {3, 5, 0}, {3, 1, 5}, {3, 4, 1},
            };

            std::vector<SphereVertex> verts;
            std::vector<uint32_t> idx;
            verts.reserve(24);
            idx.reserve(24);

            for (int f = 0; f < 8; ++f) {
                const float* p0 = pts[faces[f][0]];
                const float* p1 = pts[faces[f][1]];
                const float* p2 = pts[faces[f][2]];
                float e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
                float e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
                float nx = e1[1] * e2[2] - e1[2] * e2[1];
                float ny = e1[2] * e2[0] - e1[0] * e2[2];
                float nz = e1[0] * e2[1] - e1[1] * e2[0];
                float cx = p0[0] + p1[0] + p2[0];
                float cy = p0[1] + p1[1] + p2[1];
                float cz = p0[2] + p1[2] + p2[2];
                if (nx * cx + ny * cy + nz * cz < 0.0f) {
                    std::swap(p1, p2);
                    nx = -nx; ny = -ny; nz = -nz;
                }
                Norm3(nx, ny, nz);

                uint32_t base = static_cast<uint32_t>(verts.size());
                verts.push_back({{p0[0], p0[1], p0[2]}, {nx, ny, nz}});
                verts.push_back({{p1[0], p1[1], p1[2]}, {nx, ny, nz}});
                verts.push_back({{p2[0], p2[1], p2[2]}, {nx, ny, nz}});
                idx.insert(idx.end(), {base, base + 1, base + 2});
            }
            if (!UploadGpuMesh(m_device, verts, idx, m_asteroidMesh)) return false;
        }

        // 4. 2,200 GPU-Instanced Asteroid Belt Entries
        {
            Mulberry32 rng(424242);
            std::vector<AsteroidInstance> insts;
            insts.reserve(ASTEROID_COUNT);
            for (uint32_t i = 0; i < ASTEROID_COUNT; ++i) {
                float u1 = rng.Next(), u2 = rng.Next();
                float bell = (u1 + u2) * 0.5f;
                float rad = 8.15f + bell * 2.00f;
                float baseAng = rng.Next() * kTwoPi;

                float periodDays = 1150.0f + bell * 1050.0f;
                float periodUnif = 72.0f + bell * 20.0f;
                float omegaAcc = kTwoPi / periodDays;
                float omegaUni = kTwoPi / periodUnif;

                float yOff = (rng.Next() + rng.Next() - 1.0f) * 0.34f;
                float szRnd = rng.Next();
                float scale = 0.015f + std::pow(szRnd, 3.3f) * 0.056f;
                float spinSpd = (0.35f + rng.Next() * 1.45f) * (rng.Next() > 0.5f ? 1.0f : -1.0f);
                float seed = rng.Next();

                float ax = rng.Next() * 2.0f - 1.0f;
                float ay = rng.Next() * 2.0f - 1.0f;
                float az = rng.Next() * 2.0f - 1.0f;
                Norm3(ax, ay, az);
                float tintShade = rng.Next();

                AsteroidInstance inst{};
                inst.orbitData[0] = rad;      inst.orbitData[1] = baseAng;
                inst.orbitData[2] = omegaAcc; inst.orbitData[3] = omegaUni;
                inst.shapeData[0] = yOff;     inst.shapeData[1] = scale;
                inst.shapeData[2] = spinSpd;  inst.shapeData[3] = seed;
                inst.axisData[0]  = ax;       inst.axisData[1]  = ay;
                inst.axisData[2]  = az;       inst.axisData[3]  = tintShade;
                insts.push_back(inst);
            }

            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = static_cast<UINT>(insts.size() * sizeof(AsteroidInstance));
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA sd{insts.data(), 0, 0};
            if (FAILED(m_device->CreateBuffer(&desc, &sd, &m_asteroidInstVb))) return false;
            m_asteroidCount = static_cast<uint32_t>(insts.size());
        }

        // 5. Crisp 240-segment Unit Circle Line Strip on XZ plane for Orbit Paths
        {
            const int segs = 240;
            std::vector<RingVertex> verts;
            verts.reserve(segs + 1);
            for (int i = 0; i <= segs; ++i) {
                float ang = (static_cast<float>(i) / segs) * kTwoPi;
                verts.push_back({{std::cos(ang), 0.0f, std::sin(ang)}, {ang, 0.0f}});
            }
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = static_cast<UINT>(verts.size() * sizeof(RingVertex));
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA sd{verts.data(), 0, 0};
            if (FAILED(m_device->CreateBuffer(&desc, &sd, &m_orbitLineVb))) return false;
            m_orbitLineVertCount = static_cast<uint32_t>(verts.size());
        }

        return true;
    }

    void InitSolarSystemBodies() {
        m_bodies.clear();
        m_accumAccurateDays = 0.0;
        m_accumUniformSec = 0.0;
        m_sunSpinAngle = 0.0;

        auto addBody = [&](int id, int parentIdx, float orbitR, float rad,
                           float accDays, float uniSec, float tiltDeg, float orbitTiltDeg,
                           float spinSpd, float startAng,
                           float cr, float cg, float cb,
                           bool hasRing = false, float rIn = 0.0f, float rOut = 0.0f) {
            PlanetBody b{};
            b.id = id;
            b.parentIdx = parentIdx;
            b.orbitRadius = orbitR;
            b.radius = rad;
            b.accuratePeriodDays = accDays;
            b.uniformPeriodSec = uniSec;
            b.axialTiltRad = tiltDeg * kDeg2Rad;
            b.orbitTiltRad = orbitTiltDeg * kDeg2Rad;
            b.spinSpeed = spinSpd;
            b.orbitAngle = startAng;
            b.spinAngle = startAng * 1.7;
            b.orbitColor[0] = cr; b.orbitColor[1] = cg; b.orbitColor[2] = cb;
            b.hasRing = hasRing;
            b.ringInner = rIn;
            b.ringOuter = rOut;
            m_bodies.push_back(b);
        };

        addBody(0, -1,  2.85f, 0.16f,    87.97f,  18.0f,   0.03f, 0.0f,  0.22f, 5.35f, 0.72f, 0.70f, 0.68f); // Mercury
        addBody(1, -1,  4.05f, 0.27f,   224.70f,  28.0f, 177.40f, 0.0f, -0.14f, 2.05f, 0.94f, 0.82f, 0.58f); // Venus
        addBody(2, -1,  5.55f, 0.30f,   365.26f,  42.0f,  23.44f, 0.0f,  0.85f, 0.58f, 0.42f, 0.76f, 1.00f); // Earth
        addBody(3,  2,  0.74f, 0.095f,   27.32f,   8.5f,   6.68f, 5.14f, 0.35f, 2.05f, 0.78f, 0.82f, 0.90f); // Moon
        addBody(4, -1,  7.10f, 0.21f,   686.98f,  58.0f,  25.19f, 0.0f,  0.78f, 3.85f, 0.92f, 0.48f, 0.34f); // Mars
        addBody(5, -1, 12.15f, 0.94f,  4332.59f,  94.0f,   3.13f, 0.0f,  1.15f, 0.26f, 0.92f, 0.74f, 0.56f); // Jupiter
        addBody(6, -1, 16.00f, 0.78f, 10759.22f, 114.0f,  26.73f, 0.0f,  1.05f, 2.48f, 0.95f, 0.86f, 0.64f, true, 1.04f, 1.98f); // Saturn
        addBody(7, -1, 19.85f, 0.50f, 30688.50f, 132.0f,  97.77f, 0.0f, -0.75f, 4.55f, 0.58f, 0.90f, 0.94f, true, 0.68f, 0.94f); // Uranus
        addBody(8, -1, NEPTUNE_ORBIT_R, 0.48f, 60195.0f, 150.0f, 28.32f, 0.0f, 0.80f, 5.82f, 0.36f, 0.60f, 1.00f); // Neptune
    }

    void UpdateSimulation(float dtSec, bool snapCamera) {
        if (snapCamera) {
            m_curYaw   = WrapAngle(m_targetYaw);
            m_curPitch = m_targetPitch;
            m_curZoom  = m_targetZoom;
        } else {
            float damp = 1.0f - std::exp(-dtSec * 14.0f);
            float dYaw   = WrapAngle(m_targetYaw - m_curYaw);
            float dPitch = m_targetPitch - m_curPitch;
            float dZoom  = m_targetZoom  - m_curZoom;
            m_curYaw   = (std::fabs(dYaw)   < 1e-5f) ? WrapAngle(m_targetYaw) : WrapAngle(m_curYaw + dYaw * damp);
            m_curPitch = (std::fabs(dPitch) < 1e-5f) ? m_targetPitch          : (m_curPitch + dPitch * damp);
            m_curZoom  = (std::fabs(dZoom)  < 1e-5f) ? m_targetZoom           : (m_curZoom  + dZoom  * damp);
        }

        const double speedMult = static_cast<double>(TimeSpeedSliderToMultiplier(m_timeSpeed));
        const double dt = static_cast<double>(dtSec);

        if (!m_uniformSpeed) {
            m_accumAccurateDays += speedMult * dt;
        } else {
            m_accumUniformSec += speedMult * dt;
        }

        m_sunSpinAngle += dt * 0.085;

        for (auto& b : m_bodies) {
            double period = m_uniformSpeed
                ? static_cast<double>(b.uniformPeriodSec)
                : static_cast<double>(b.accuratePeriodDays);
            double omega = static_cast<double>(kTwoPi) / period;
            b.orbitAngle += omega * speedMult * dt;
            if (b.orbitAngle > static_cast<double>(kTwoPi) * 1000.0) {
                b.orbitAngle = std::fmod(b.orbitAngle, static_cast<double>(kTwoPi));
            }
            double spinMult = std::clamp(std::pow(speedMult, 0.35), 0.35, 3.5);
            b.spinAngle += static_cast<double>(b.spinSpeed) * spinMult * dt;
        }

        for (auto& b : m_bodies) {
            float ang = static_cast<float>(b.orbitAngle);
            float lx = std::cos(ang) * b.orbitRadius;
            float lz = std::sin(ang) * b.orbitRadius;
            float ly = 0.0f;
            if (std::fabs(b.orbitTiltRad) > 1e-4f) {
                float ct = std::cos(b.orbitTiltRad), st = std::sin(b.orbitTiltRad);
                float ny = ly * ct - lz * st;
                float nz = ly * st + lz * ct;
                ly = ny; lz = nz;
            }

            if (b.parentIdx >= 0 && b.parentIdx < static_cast<int>(m_bodies.size())) {
                const auto& par = m_bodies[b.parentIdx];
                b.worldPos[0] = par.worldPos[0] + lx;
                b.worldPos[1] = par.worldPos[1] + ly;
                b.worldPos[2] = par.worldPos[2] + lz;
            } else {
                b.worldPos[0] = lx;
                b.worldPos[1] = ly;
                b.worldPos[2] = lz;
            }
        }
    }

    void ComputeCamera(uint32_t w, uint32_t h,
                       std::array<float, 16>& outVp, std::array<float, 16>& outInvVp,
                       float outEye[3], float outRight[3], float outUp[3],
                       float& outAspect, float& outFovY) {
        outAspect = static_cast<float>(w) / std::max(1.0f, static_cast<float>(h));
        outFovY = CAM_FOV_Y;

        float tanHalfY = std::tan(outFovY * 0.5f);
        float tanHalfX = tanHalfY * outAspect;

        float cp = std::cos(m_curPitch);
        float sp = std::sin(m_curPitch);
        float distX = SYSTEM_FIT_R / (tanHalfX * 0.89f) + SYSTEM_FIT_R * cp * 0.28f;
        float vertFactor = std::max(0.32f, std::fabs(sp) * 0.96f + 0.10f);
        float distY = (SYSTEM_FIT_R * vertFactor) / (tanHalfY * 0.86f) + SYSTEM_FIT_R * cp * 0.36f;
        float baseDist = std::max(distX, distY);
        float camDist = std::clamp(baseDist * m_curZoom, SUN_RADIUS * 2.5f, 380.0f);

        outEye[0] = camDist * cp * std::sin(m_curYaw);
        outEye[1] = camDist * sp;
        outEye[2] = camDist * cp * std::cos(m_curYaw);

        const float center[3]  = {0.0f, 0.0f, 0.0f};
        const float worldUp[3] = {0.0f, 1.0f, 0.0f};
        float fwd[3]{};

        auto view = MatLookAtRH(outEye, center, worldUp, outRight, outUp, fwd);
        auto proj = MatPerspectiveRH_ZO(outFovY, outAspect, 0.25f, 750.0f);

        // Taskbar + perspective foreshortening vertical lens shift
        float perspShiftNdc = 0.0f;
        float zNear = baseDist - NEPTUNE_ORBIT_R * cp;
        float zFar  = baseDist + NEPTUNE_ORBIT_R * cp;
        if (zNear > 4.0f && zFar > 4.0f) {
            float ndcNear = (-NEPTUNE_ORBIT_R * sp) / (zNear * tanHalfY);
            float ndcFar  = ( NEPTUNE_ORBIT_R * sp) / (zFar  * tanHalfY);
            float midNdc  = 0.5f * (ndcNear + ndcFar);
            float zoomFade = Smoothstep(0.28f, 0.92f, m_curZoom);
            perspShiftNdc = -midNdc * 0.55f * zoomFade;
        }

        float shiftNdcY = std::clamp(m_taskbarOffsetNdc + perspShiftNdc, -0.05f, 0.18f);
        proj[9] = -shiftNdcY;

        outVp = MatMul(proj, view);
        outInvVp = MatInvert(outVp);

        float cu = 0.5f, cv = 0.5f, ru = 0.5f, rv = 0.5f, uu = 0.5f, uv = 0.5f;
        SunCircle next{};
        if (ProjectPoint(outVp, 0.0f, 0.0f, 0.0f, cu, cv) &&
            ProjectPoint(outVp, outRight[0] * SUN_RADIUS, outRight[1] * SUN_RADIUS, outRight[2] * SUN_RADIUS, ru, rv) &&
            ProjectPoint(outVp, outUp[0] * SUN_RADIUS, outUp[1] * SUN_RADIUS, outUp[2] * SUN_RADIUS, uu, uv)) {
            next.u = cu;
            next.v = cv;
            next.rU = std::max(0.015f, std::fabs(ru - cu) * 1.35f);
            next.rV = std::max(0.015f, std::fabs(uv - cv) * 1.35f);
            next.valid = true;
        }
        {
            std::lock_guard<std::mutex> lock(m_sunMutex);
            m_sunCircle = next;
        }
    }

    void RenderPasses(ID3D11RenderTargetView* targetRtv, uint32_t outW, uint32_t outH, float elapsedSec) {
        std::array<float, 16> vp{}, invVp{};
        float eye[3]{}, camRight[3]{}, camUp[3]{};
        float aspect = 1.0f, fovY = CAM_FOV_Y;
        ComputeCamera(outW, outH, vp, invVp, eye, camRight, camUp, aspect, fovY);

        auto setFrameCB = [&](uint32_t resW, uint32_t resH) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_cbFrame.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                auto* cb = static_cast<FrameCBData*>(mapped.pData);
                std::memcpy(cb->vp, vp.data(), sizeof(cb->vp));
                std::memcpy(cb->invVp, invVp.data(), sizeof(cb->invVp));
                cb->eyePosTime[0] = eye[0]; cb->eyePosTime[1] = eye[1]; cb->eyePosTime[2] = eye[2]; cb->eyePosTime[3] = elapsedSec;
                cb->camRight[0] = camRight[0]; cb->camRight[1] = camRight[1]; cb->camRight[2] = camRight[2]; cb->camRight[3] = aspect;
                cb->camUp[0] = camUp[0]; cb->camUp[1] = camUp[1]; cb->camUp[2] = camUp[2]; cb->camUp[3] = fovY;
                cb->resParams[0] = static_cast<float>(resW);
                cb->resParams[1] = static_cast<float>(resH);
                cb->resParams[2] = m_starDensity;
                cb->resParams[3] = m_showOrbits ? 1.0f : 0.0f;
                cb->simParams[0] = static_cast<float>(m_accumAccurateDays);
                cb->simParams[1] = static_cast<float>(m_accumUniformSec);
                cb->simParams[2] = SUN_RADIUS;
                cb->simParams[3] = 0.62f;
                m_context->Unmap(m_cbFrame.Get(), 0);
            }
        };

        auto setObjCB = [&](const ObjectCBData& data) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_cbObject.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &data, sizeof(ObjectCBData));
                m_context->Unmap(m_cbObject.Get(), 0);
            }
        };

        auto bindMesh = [&](const GpuMesh& m) {
            UINT offset = 0;
            ID3D11Buffer* vb = m.vb.Get();
            m_context->IASetVertexBuffers(0, 1, &vb, &m.stride, &offset);
            m_context->IASetIndexBuffer(m.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        };

        ID3D11Buffer* cbs[2] = {m_cbFrame.Get(), m_cbObject.Get()};
        m_context->VSSetConstantBuffers(0, 2, cbs);
        m_context->PSSetConstantBuffers(0, 2, cbs);
        ID3D11SamplerState* samps[1] = {m_samplerLinear.Get()};
        m_context->PSSetSamplers(0, 1, samps);

        // Pass 1: HDR 3D Scene -> m_sceneHdrRtv (using cached static 3D sky backdrop!)
        {
            setFrameCB(m_sceneWidth, m_sceneHeight);
            D3D11_VIEWPORT vpScene{0, 0, static_cast<float>(m_sceneWidth), static_cast<float>(m_sceneHeight), 0, 1};

            // 1a. Deep-Space Backdrop (re-rendered ONLY when camera, StarDensity, or size changes)
            const bool skyNeedsUpdate = m_skyCacheDirty
                || (outW != m_skyCachedOutW)
                || (outH != m_skyCachedOutH)
                || (std::fabs(WrapAngle(m_curYaw - m_skyCachedYaw)) > 1e-4f)
                || (std::fabs(m_curPitch - m_skyCachedPitch) > 1e-4f)
                || (std::fabs(m_curZoom - m_skyCachedZoom) > 1e-4f)
                || (std::fabs(m_taskbarOffsetNdc - m_skyCachedTaskbarNdc) > 1e-4f)
                || (std::fabs(m_starDensity - m_skyCachedStarDensity) > 1e-4f);

            if (skyNeedsUpdate) {
                ID3D11RenderTargetView* skyRtv = m_skyCacheRtv.Get();
                m_context->OMSetRenderTargets(1, &skyRtv, nullptr);
                m_context->RSSetViewports(1, &vpScene);
                m_context->RSSetState(m_rsNoCull.Get());
                m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
                m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
                m_context->IASetInputLayout(nullptr);
                m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                m_context->VSSetShader(m_vsSky.Get(), nullptr, 0);
                m_context->PSSetShader(m_psSky.Get(), nullptr, 0);
                m_context->Draw(3, 0);

                m_skyCacheDirty        = false;
                m_skyCachedOutW        = outW;
                m_skyCachedOutH        = outH;
                m_skyCachedYaw         = m_curYaw;
                m_skyCachedPitch       = m_curPitch;
                m_skyCachedZoom        = m_curZoom;
                m_skyCachedTaskbarNdc  = m_taskbarOffsetNdc;
                m_skyCachedStarDensity = m_starDensity;
            }

            // Blit cached HDR sky directly into m_sceneHdrTex (~0.02 ms idle; no ClearRTV needed)
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
            m_context->CopyResource(m_sceneHdrTex.Get(), m_skyCacheTex.Get());

            ID3D11RenderTargetView* rtv = m_sceneHdrRtv.Get();
            m_context->OMSetRenderTargets(1, &rtv, m_sceneDsv.Get());
            m_context->RSSetViewports(1, &vpScene);
            m_context->ClearDepthStencilView(m_sceneDsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
            m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

            // 1b. Opaque 3D Celestial Bodies
            m_context->RSSetState(m_rsCullBack.Get());
            m_context->OMSetDepthStencilState(m_dssDefault.Get(), 0);
            m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

            // 1b-i. 2,200 GPU-Instanced Rocky Asteroids
            {
                m_context->IASetInputLayout(m_ilAsteroid.Get());
                m_context->VSSetShader(m_vsAsteroid.Get(), nullptr, 0);
                m_context->PSSetShader(m_psAsteroid.Get(), nullptr, 0);
                ID3D11Buffer* vbs[2] = {m_asteroidMesh.vb.Get(), m_asteroidInstVb.Get()};
                UINT strides[2] = {m_asteroidMesh.stride, sizeof(AsteroidInstance)};
                UINT offsets[2] = {0, 0};
                m_context->IASetVertexBuffers(0, 2, vbs, strides, offsets);
                m_context->IASetIndexBuffer(m_asteroidMesh.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                m_context->DrawIndexedInstanced(m_asteroidMesh.indexCount, m_asteroidCount, 0, 0, 0);
            }

            // 1b-ii. The Sun
            {
                m_context->IASetInputLayout(m_ilSphere.Get());
                m_context->VSSetShader(m_vsSun.Get(), nullptr, 0);
                m_context->PSSetShader(m_psSun.Get(), nullptr, 0);
                bindMesh(m_sphereMesh);

                auto model = MatMul(MatRotateY(static_cast<float>(m_sunSpinAngle)), MatScale(SUN_RADIUS, SUN_RADIUS, SUN_RADIUS));
                ObjectCBData obj{};
                std::memcpy(obj.model, model.data(), sizeof(obj.model));
                obj.planetInfo[1] = SUN_RADIUS;
                obj.planetInfo[2] = elapsedSec;
                setObjCB(obj);
                m_context->DrawIndexed(m_sphereMesh.indexCount, 0, 0);
            }

            // 1b-iii. All 8 Planets + Earth's Moon
            {
                m_context->VSSetShader(m_vsPlanet.Get(), nullptr, 0);
                m_context->PSSetShader(m_psPlanet.Get(), nullptr, 0);
                bindMesh(m_sphereMesh);

                for (const auto& b : m_bodies) {
                    auto trans = MatTranslate(b.worldPos[0], b.worldPos[1], b.worldPos[2]);
                    auto tilt  = MatRotateZ(b.axialTiltRad);
                    auto spin  = MatRotateY(static_cast<float>(b.spinAngle));
                    auto scale = MatScale(b.radius, b.radius, b.radius);
                    auto model = MatMul(trans, MatMul(tilt, MatMul(spin, scale)));

                    ObjectCBData obj{};
                    std::memcpy(obj.model, model.data(), sizeof(obj.model));
                    obj.planetInfo[0] = static_cast<float>(b.id);
                    obj.planetInfo[1] = b.radius;
                    obj.planetInfo[2] = elapsedSec;
                    obj.planetInfo[3] = (b.id == 6) ? 1.0f : 0.0f;

                    if (b.id == 6) {
                        obj.extraA[0] = tilt[4];
                        obj.extraA[1] = tilt[5];
                        obj.extraA[2] = tilt[6];
                        obj.extraA[3] = b.ringInner;
                        obj.extraB[0] = b.ringOuter;
                    }
                    setObjCB(obj);
                    m_context->DrawIndexed(m_sphereMesh.indexCount, 0, 0);
                }
            }

            // 1c. Transparent & Luminous Elements
            m_context->OMSetDepthStencilState(m_dssReadOnly.Get(), 0);
            m_context->OMSetBlendState(m_bsAlpha.Get(), nullptr, 0xFFFFFFFF);

            // 1c-i. Asteroid Belt Dust Ribbon
            {
                m_context->RSSetState(m_rsNoCull.Get());
                m_context->IASetInputLayout(m_ilRing.Get());
                m_context->VSSetShader(m_vsBeltDust.Get(), nullptr, 0);
                m_context->PSSetShader(m_psBeltDust.Get(), nullptr, 0);
                bindMesh(m_beltDustMesh);

                auto model = MatIdentity();
                ObjectCBData obj{};
                std::memcpy(obj.model, model.data(), sizeof(obj.model));
                setObjCB(obj);
                m_context->DrawIndexed(m_beltDustMesh.indexCount, 0, 0);
            }

            // 1c-ii. Orbit Lines
            if (m_showOrbits) {
                m_context->RSSetState(m_rsLines.Get());
                m_context->IASetInputLayout(m_ilRing.Get());
                m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
                m_context->VSSetShader(m_vsOrbit.Get(), nullptr, 0);
                m_context->PSSetShader(m_psOrbit.Get(), nullptr, 0);

                UINT stride = sizeof(RingVertex), offset = 0;
                ID3D11Buffer* vb = m_orbitLineVb.Get();
                m_context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);

                for (const auto& b : m_bodies) {
                    float cx = 0.0f, cy = 0.0f, cz = 0.0f;
                    if (b.parentIdx >= 0 && b.parentIdx < static_cast<int>(m_bodies.size())) {
                        cx = m_bodies[b.parentIdx].worldPos[0];
                        cy = m_bodies[b.parentIdx].worldPos[1];
                        cz = m_bodies[b.parentIdx].worldPos[2];
                    }
                    auto model = MatMul(MatTranslate(cx, cy, cz),
                                        MatMul(MatRotateX(b.orbitTiltRad),
                                               MatScale(b.orbitRadius, 1.0f, b.orbitRadius)));

                    ObjectCBData obj{};
                    std::memcpy(obj.model, model.data(), sizeof(obj.model));
                    obj.extraA[0] = b.orbitColor[0];
                    obj.extraA[1] = b.orbitColor[1];
                    obj.extraA[2] = b.orbitColor[2];
                    obj.extraA[3] = static_cast<float>(std::fmod(b.orbitAngle, static_cast<double>(kTwoPi)));
                    obj.extraB[1] = (b.parentIdx >= 0) ? 0.34f : 0.42f;
                    setObjCB(obj);
                    m_context->Draw(m_orbitLineVertCount, 0);
                }
                m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            }

            // 1c-iii. Planetary Rings (Saturn & Uranus)
            {
                m_context->RSSetState(m_rsNoCull.Get());
                m_context->IASetInputLayout(m_ilRing.Get());
                m_context->VSSetShader(m_vsRing.Get(), nullptr, 0);
                m_context->PSSetShader(m_psRing.Get(), nullptr, 0);

                for (const auto& b : m_bodies) {
                    if (!b.hasRing) continue;
                    const GpuMesh& rMesh = (b.id == 6) ? m_saturnRingMesh : m_uranusRingMesh;
                    bindMesh(rMesh);
                    auto model = MatMul(MatTranslate(b.worldPos[0], b.worldPos[1], b.worldPos[2]),
                                        MatRotateZ(b.axialTiltRad));

                    ObjectCBData obj{};
                    std::memcpy(obj.model, model.data(), sizeof(obj.model));
                    obj.planetInfo[0] = static_cast<float>(b.id);
                    obj.planetInfo[1] = b.radius;
                    setObjCB(obj);
                    m_context->DrawIndexed(rMesh.indexCount, 0, 0);
                }
            }

            // 1c-iv. Volumetric HDR Solar Corona Billboard
            {
                m_context->RSSetState(m_rsNoCull.Get());
                m_context->OMSetBlendState(m_bsAdditive.Get(), nullptr, 0xFFFFFFFF);
                m_context->IASetInputLayout(nullptr);
                m_context->VSSetShader(m_vsCorona.Get(), nullptr, 0);
                m_context->PSSetShader(m_psCorona.Get(), nullptr, 0);
                m_context->Draw(6, 0);
            }
        }

        // Pass 2: Half-Resolution Separable HDR Bloom
        ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
        {
            D3D11_VIEWPORT vpBloom{0, 0, static_cast<float>(m_bloomWidth), static_cast<float>(m_bloomHeight), 0, 1};
            m_context->RSSetViewports(1, &vpBloom);
            m_context->RSSetState(m_rsNoCull.Get());
            m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
            m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
            m_context->IASetInputLayout(nullptr);
            m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            m_context->VSSetShader(m_vsPost.Get(), nullptr, 0);

            ID3D11RenderTargetView* rtvA = m_bloomRtvA.Get();
            m_context->OMSetRenderTargets(1, &rtvA, nullptr);
            ID3D11ShaderResourceView* srvScene = m_sceneHdrSrv.Get();
            m_context->PSSetShaderResources(0, 1, &srvScene);
            m_context->PSSetShader(m_psBrightPass.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 1, nullSrvs);

            const float blurScales[2] = {1.35f, 2.85f};
            m_context->PSSetShader(m_psBlur.Get(), nullptr, 0);
            for (float scale : blurScales) {
                ID3D11RenderTargetView* rtvB = m_bloomRtvB.Get();
                m_context->OMSetRenderTargets(1, &rtvB, nullptr);
                ID3D11ShaderResourceView* srvA = m_bloomSrvA.Get();
                m_context->PSSetShaderResources(0, 1, &srvA);
                ObjectCBData objH{};
                objH.extraB[2] = scale / static_cast<float>(m_bloomWidth);
                objH.extraB[3] = 0.0f;
                setObjCB(objH);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 1, nullSrvs);

                m_context->OMSetRenderTargets(1, &rtvA, nullptr);
                ID3D11ShaderResourceView* srvB = m_bloomSrvB.Get();
                m_context->PSSetShaderResources(0, 1, &srvB);
                ObjectCBData objV{};
                objV.extraB[2] = 0.0f;
                objV.extraB[3] = scale / static_cast<float>(m_bloomHeight);
                setObjCB(objV);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 1, nullSrvs);
            }
        }

        // Pass 3: Final ACES Composite + IGN Dither -> BackBuffer
        {
            setFrameCB(outW, outH);
            D3D11_VIEWPORT vpOut{0, 0, static_cast<float>(outW), static_cast<float>(outH), 0, 1};
            m_context->OMSetRenderTargets(1, &targetRtv, nullptr);
            m_context->RSSetViewports(1, &vpOut);
            m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
            m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

            ID3D11ShaderResourceView* srvs[2] = {m_sceneHdrSrv.Get(), m_bloomSrvA.Get()};
            m_context->PSSetShaderResources(0, 2, srvs);
            m_context->PSSetShader(m_psComposite.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 2, nullSrvs);
        }
    }

    void RunGpuTimestampBenchmark(ID3D11RenderTargetView* targetRtv, uint32_t outW, uint32_t outH, float baseElapsedSec) {
        D3D11_QUERY_DESC qDisjDesc{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        D3D11_QUERY_DESC qTsDesc{D3D11_QUERY_TIMESTAMP, 0};
        ComPtr<ID3D11Query> qDisj, qStart, qEnd;
        if (FAILED(m_device->CreateQuery(&qDisjDesc, &qDisj)) ||
            FAILED(m_device->CreateQuery(&qTsDesc,   &qStart)) ||
            FAILED(m_device->CreateQuery(&qTsDesc,   &qEnd))) {
            return;
        }

        auto measureFrame = [&](bool forceSkyDirty, float tSec, double& outMs) -> bool {
            if (forceSkyDirty) m_skyCacheDirty = true;
            m_context->Begin(qDisj.Get());
            m_context->End(qStart.Get());
            RenderPasses(targetRtv, outW, outH, tSec);
            m_context->End(qEnd.Get());
            m_context->End(qDisj.Get());
            m_context->Flush();

            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjData{};
            UINT64 t0 = 0, t1 = 0;
            while (m_context->GetData(qDisj.Get(), &disjData, sizeof(disjData), 0) == S_FALSE) { Sleep(0); }
            while (m_context->GetData(qStart.Get(), &t0, sizeof(t0), 0) == S_FALSE) { Sleep(0); }
            while (m_context->GetData(qEnd.Get(),   &t1, sizeof(t1), 0) == S_FALSE) { Sleep(0); }
            if (disjData.Disjoint || disjData.Frequency == 0 || t1 < t0) return false;
            outMs = (static_cast<double>(t1 - t0) * 1000.0) / static_cast<double>(disjData.Frequency);
            return true;
        };

        // Warmup GPU clocks + measure dirty-sky (camera moving) vs steady-state cached-sky idle
        double dummy = 0.0;
        for (int i = 0; i < 12; ++i) {
            measureFrame(i == 0, baseElapsedSec + i * (1.0f / 60.0f), dummy);
        }

        std::vector<double> dirtySamples;
        for (int i = 0; i < 15; ++i) {
            double ms = 0.0;
            if (measureFrame(true, baseElapsedSec + i * (1.0f / 60.0f), ms)) dirtySamples.push_back(ms);
        }
        // Prime cache cleanly once before idle measurement
        measureFrame(true, baseElapsedSec, dummy);

        std::vector<double> idleSamples;
        for (int i = 0; i < 60; ++i) {
            double ms = 0.0;
            if (measureFrame(false, baseElapsedSec + (i + 1) * (1.0f / 60.0f), ms)) idleSamples.push_back(ms);
        }

        auto stats = [](std::vector<double>& s, double& outMed, double& outAvg, double& outMin) {
            if (s.empty()) { outMed = outAvg = outMin = -1.0; return; }
            std::sort(s.begin(), s.end());
            outMin = s.front();
            outMed = s[s.size() / 2];
            double sum = 0.0;
            for (double v : s) sum += v;
            outAvg = sum / static_cast<double>(s.size());
        };

        double dirtyMed = 0.0, dirtyAvg = 0.0, dirtyMin = 0.0;
        double idleMed  = 0.0, idleAvg  = 0.0, idleMin  = 0.0;
        stats(dirtySamples, dirtyMed, dirtyAvg, dirtyMin);
        stats(idleSamples,  idleMed,  idleAvg,  idleMin);

        wchar_t msg[256]{};
        swprintf_s(msg, L"SolarSystem GPU Timestamp (%ux%u): idle_cached med=%.3fms avg=%.3fms min=%.3fms | sky_dirty med=%.3fms avg=%.3fms | ast_tris=%u sphere_tris=%u",
                   outW, outH, idleMed, idleAvg, idleMin, dirtyMed, dirtyAvg,
                   (m_asteroidMesh.indexCount / 3) * m_asteroidCount,
                   m_sphereMesh.indexCount / 3);
        Logger::Info(msg);
    }

    SceneDescriptor m_desc;
    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    std::wstring m_shaderDir;

    uint32_t m_width = 1;
    uint32_t m_height = 1;
    uint32_t m_sceneWidth = 1;
    uint32_t m_sceneHeight = 1;
    uint32_t m_bloomWidth = 1;
    uint32_t m_bloomHeight = 1;
    float m_renderScale = 1.0f;
    float m_taskbarOffsetNdc = 0.044f;

    float m_timeSpeed = 0.50f;
    float m_starDensity = 0.65f;
    bool  m_showOrbits = true;
    bool  m_uniformSpeed = false;

    float m_targetYaw   = CAM_DEFAULT_YAW;
    float m_targetPitch = CAM_DEFAULT_PITCH;
    float m_targetZoom  = CAM_DEFAULT_ZOOM;
    float m_curYaw      = CAM_DEFAULT_YAW;
    float m_curPitch    = CAM_DEFAULT_PITCH;
    float m_curZoom     = CAM_DEFAULT_ZOOM;

    double m_accumAccurateDays = 0.0;
    double m_accumUniformSec   = 0.0;
    double m_sunSpinAngle      = 0.0;
    std::vector<PlanetBody> m_bodies;

    mutable std::mutex m_sunMutex;
    SunCircle m_sunCircle{};

    ComPtr<ID3D11Texture2D>          m_sceneHdrTex;
    ComPtr<ID3D11RenderTargetView>   m_sceneHdrRtv;
    ComPtr<ID3D11ShaderResourceView> m_sceneHdrSrv;
    ComPtr<ID3D11Texture2D>          m_skyCacheTex;
    ComPtr<ID3D11RenderTargetView>   m_skyCacheRtv;
    ComPtr<ID3D11ShaderResourceView> m_skyCacheSrv;
    bool     m_skyCacheDirty        = true;
    uint32_t m_skyCachedOutW        = 0;
    uint32_t m_skyCachedOutH        = 0;
    float    m_skyCachedYaw         = 0.0f;
    float    m_skyCachedPitch       = 0.0f;
    float    m_skyCachedZoom        = 0.0f;
    float    m_skyCachedTaskbarNdc  = 0.0f;
    float    m_skyCachedStarDensity = -1.0f;
    bool     m_benchGpu             = false;

    ComPtr<ID3D11Texture2D>          m_sceneDepthTex;
    ComPtr<ID3D11DepthStencilView>   m_sceneDsv;
    ComPtr<ID3D11ShaderResourceView> m_sceneDepthSrv;

    ComPtr<ID3D11Texture2D>          m_bloomTexA, m_bloomTexB;
    ComPtr<ID3D11RenderTargetView>   m_bloomRtvA, m_bloomRtvB;
    ComPtr<ID3D11ShaderResourceView> m_bloomSrvA, m_bloomSrvB;

    ComPtr<ID3D11VertexShader> m_vsSky, m_vsSun, m_vsCorona, m_vsPlanet, m_vsRing;
    ComPtr<ID3D11VertexShader> m_vsAsteroid, m_vsBeltDust, m_vsOrbit, m_vsPost;
    ComPtr<ID3D11PixelShader>  m_psSky, m_psSun, m_psCorona, m_psPlanet, m_psRing;
    ComPtr<ID3D11PixelShader>  m_psAsteroid, m_psBeltDust, m_psOrbit;
    ComPtr<ID3D11PixelShader>  m_psBrightPass, m_psBlur, m_psComposite;

    ComPtr<ID3D11InputLayout> m_ilSphere, m_ilRing, m_ilAsteroid;

    ComPtr<ID3D11Buffer>            m_cbFrame, m_cbObject;
    ComPtr<ID3D11RasterizerState>   m_rsCullBack, m_rsNoCull, m_rsLines;
    ComPtr<ID3D11DepthStencilState> m_dssDefault, m_dssReadOnly, m_dssNoDepth;
    ComPtr<ID3D11BlendState>        m_bsAlpha, m_bsAdditive;
    ComPtr<ID3D11SamplerState>      m_samplerLinear;

    GpuMesh m_sphereMesh;
    GpuMesh m_saturnRingMesh;
    GpuMesh m_uranusRingMesh;
    GpuMesh m_beltDustMesh;
    GpuMesh m_asteroidMesh;
    ComPtr<ID3D11Buffer> m_asteroidInstVb;
    uint32_t m_asteroidCount = 0;

    ComPtr<ID3D11Buffer> m_orbitLineVb;
    uint32_t m_orbitLineVertCount = 0;
};

} // namespace

std::unique_ptr<IWallpaperScene> CreateSolarSystemScene() {
    return std::make_unique<SolarSystemScene>();
}

} // namespace suite

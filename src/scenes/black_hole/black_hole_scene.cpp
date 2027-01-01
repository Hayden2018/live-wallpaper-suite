// scenes/black_hole/black_hole_scene.cpp
// Ported Gravitational Black Hole (v4) plugin scene for LiveWallpaperSuite:
//   - Exact Schwarzschild null-geodesic raymarcher (208 adaptive Verlet steps)
//   - Two-component volumetric accretion disk (360-degree C-infinity seamless
//     sheared plasma striations + billowing 3D turbulent foreground dust torus)
//   - Hair-thin surgical photon ring + dual-scale separable HDR bloom + ACES + IGN
//   - 3 Themes (Gargantua Gold / Blue Quasar / Crimson Void)
//   - Smart multi-aspect framing + taskbar-aware vertical balance
//   - Desktop drag-orbit (shortest-arc yaw damping) + scroll zoom (Ctrl+Scroll safe)

#include "core/d3d_utils.h"
#include "core/desktop_host.h"
#include "core/wallpaper_scene.h"
#include "scenes/black_hole/resources.h"
#include "scenes/scene_registry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <mutex>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

constexpr float BH_GRAB_RADIUS_H  = 8.40f;
constexpr float BH_GRAB_RADIUS_V  = 5.60f;
constexpr float DISK_FIT_HALF_W   = 13.40f;
constexpr float CAM_FOV_Y         = 0.64f;

constexpr float CAM_DEFAULT_YAW   = 0.00f;
constexpr float CAM_DEFAULT_PITCH = 0.135f;
constexpr float CAM_DEFAULT_ZOOM  = 1.00f;
constexpr float MIN_PITCH         = -1.40f;
constexpr float MAX_PITCH         =  1.40f;
constexpr float MIN_ZOOM          =  0.38f;
constexpr float MAX_ZOOM          =  1.75f;
constexpr float CINEMATIC_ROLL    = -0.155f;

struct alignas(16) FrameCBData {
    float invVp[16];
    float eyePosTime[4];
    float camRight[4];
    float camUp[4];
    float resParams[4];
    float simParams[4];
};

struct alignas(16) PostCBData {
    float postParams[4];
};

struct ScreenEllipse {
    float u = 0.5f;
    float v = 0.5f;
    float rU = 0.14f;
    float rV = 0.14f;
    bool valid = false;
};

float DiskSpeedSliderToMultiplier(float t) {
    float c = Clamp01(t);
    if (c <= 0.5f) {
        return 0.1f * std::pow(10.0f, c / 0.5f);
    }
    return std::pow(4.0f, (c - 0.5f) / 0.5f);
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

std::array<float, 16> MatLookAtRHWithRoll(const float eye[3], const float center[3], const float up[3],
                                          float rollRad, float outRight[3], float outUp[3]) {
    float zx = eye[0] - center[0], zy = eye[1] - center[1], zz = eye[2] - center[2];
    Norm3(zx, zy, zz);
    float xx = up[1] * zz - up[2] * zy;
    float xy = up[2] * zx - up[0] * zz;
    float xz = up[0] * zy - up[1] * zx;
    float xl = std::sqrt(xx * xx + xy * xy + xz * xz);
    if (xl < 1e-6f) { xx = 1.0f; xy = 0.0f; xz = 0.0f; } else { xx /= xl; xy /= xl; xz /= xl; }
    float yx = zy * xz - zz * xy;
    float yy = zz * xx - zx * xz;
    float yz = zx * xy - zy * xx;

    if (std::fabs(rollRad) > 1e-5f) {
        float cr = std::cos(rollRad), sr = std::sin(rollRad);
        float rx = xx * cr + yx * sr;
        float ry = xy * cr + yy * sr;
        float rz = xz * cr + yz * sr;
        float ux = -xx * sr + yx * cr;
        float uy = -xy * sr + yy * cr;
        float uz = -xz * sr + yz * cr;
        xx = rx; xy = ry; xz = rz;
        yx = ux; yy = uy; yz = uz;
    }

    outRight[0] = xx; outRight[1] = xy; outRight[2] = xz;
    outUp[0]    = yx; outUp[1]    = yy; outUp[2]    = yz;

    std::array<float, 16> m{};
    m[0] = xx; m[1] = yx; m[2]  = zx; m[3]  = 0.0f;
    m[4] = xy; m[5] = yy; m[6]  = zy; m[7]  = 0.0f;
    m[8] = xz; m[9] = yz; m[10] = zz; m[11] = 0.0f;
    m[12] = -(xx * eye[0] + xy * eye[1] + xz * eye[2]);
    m[13] = -(yx * eye[0] + yy * eye[1] + yz * eye[2]);
    m[14] = -(zx * eye[0] + zy * eye[1] + zz * eye[2]);
    m[15] = 1.0f;
    return m;
}

SceneDescriptor BuildBlackHoleDescriptor() {
    SceneDescriptor d{};
    d.id              = SceneId::BlackHole;
    d.key             = "black_hole";
    d.shortLabel      = L"Black Hole";
    d.displayName     = L"Black Hole";
    d.interactionHint = L"Drag the Black Hole to orbit • Scroll to zoom";

    d.controls.push_back(ControlSpec::MakePillGroup(
        "Theme", L"Color Theme", 0,
        {
            {L"Gargantua Gold", true, 0.98f, 0.72f, 0.28f},
            {L"Blue Quasar",    true, 0.36f, 0.76f, 1.00f},
            {L"Crimson Void",   true, 0.96f, 0.28f, 0.24f},
        },
        0));

    d.controls.push_back(ControlSpec::MakeSlider(
        "DiskSpeed", L"Disk Speed", 0.50f, true, 0, {},
        [](float v, const SceneParams&) -> std::wstring {
            wchar_t buf[32]{};
            swprintf_s(buf, L"%.2fx", DiskSpeedSliderToMultiplier(v));
            return buf;
        }));

    d.controls.push_back(ControlSpec::MakeSlider(
        "StarDensity", L"Star Density", 0.62f, false, 0, {},
        [](float v, const SceneParams&) -> std::wstring {
            if (v < 0.01f) return L"Off";
            wchar_t buf[24]{};
            swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(v * 100.0f)));
            return buf;
        }));

    d.controls.push_back(ControlSpec::MakeSlider(
        "GlowLevel", L"Lensing Glow", 0.62f, false, 0));

    d.hiddenKeys = {
        {"CamYaw",   CAM_DEFAULT_YAW},
        {"CamPitch", CAM_DEFAULT_PITCH},
        {"CamZoom",  CAM_DEFAULT_ZOOM},
    };
    return d;
}

class BlackHoleScene final : public IWallpaperScene {
public:
    BlackHoleScene() : m_desc(BuildBlackHoleDescriptor()) {}
    ~BlackHoleScene() override { Shutdown(); }

    const SceneDescriptor& Descriptor() const override { return m_desc; }

    bool Init(const SceneInitContext& ctx, const SceneParams& initialParams) override {
        Shutdown();
        m_device = ctx.device;
        m_context = ctx.context;
        m_width = std::max<uint32_t>(1, ctx.width);
        m_height = std::max<uint32_t>(1, ctx.height);
        m_renderScale = std::clamp(ctx.renderScale, 0.25f, 1.0f);
        m_taskbarShiftNdc = std::clamp(ctx.taskbarOffsetNdc, -0.08f, 0.10f);
        m_shaderDir = ctx.shaderDir;
        m_diskPhaseSec = 0.0;

        ApplyParams(initialParams, true);
        m_curYaw   = m_targetYaw;
        m_curPitch = m_targetPitch;
        m_curZoom  = m_targetZoom;

        if (!CreateStatesAndBuffers()) return false;
        if (!CreateOffscreenTargets()) return false;
        if (!LoadShaders(false)) return false;

        // Populate initial hit ellipse immediately so desktop drag works before frame 1
        std::array<float, 16> vp{}, invVp{};
        float eye[3]{}, cr[3]{}, cu[3]{};
        float asp = 1.0f, fov = CAM_FOV_Y, dist = 30.0f;
        ComputeCamera(m_width, m_height, vp, invVp, eye, cr, cu, asp, fov, dist);
        return true;
    }

    bool Resize(uint32_t width, uint32_t height, float /*taskbarBottomFrac*/, float taskbarOffsetNdc) override {
        m_taskbarShiftNdc = std::clamp(taskbarOffsetNdc, -0.08f, 0.10f);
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
        m_diskSpeed   = Clamp01(params.Get("DiskSpeed", 0.50f));
        m_starDensity = Clamp01(params.Get("StarDensity", 0.62f));
        m_glowLevel   = Clamp01(params.Get("GlowLevel", 0.62f));
        m_themeId     = std::clamp(params.GetInt("Theme", 0), 0, 2);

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
        if (!m_context || !backBufferRtv || !m_psBlackHole) return;
        UpdateSimulation(dtSec, false);
        RenderPasses(backBufferRtv, outW, outH, elapsedSec);
    }

    void Shutdown() override {
        if (m_context) {
            ID3D11ShaderResourceView* nullSrvs[5] = {};
            m_context->PSSetShaderResources(0, 5, nullSrvs);
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
        }
        m_samplerLinear.Reset();
        m_dssNoDepth.Reset();
        m_rsNoCull.Reset();
        m_cbPost.Reset();
        m_cbFrame.Reset();
        m_psComposite.Reset();
        m_psBlur.Reset();
        m_psDownsample.Reset();
        m_psBrightPass.Reset();
        m_psDynamic.Reset();
        m_psBake.Reset();
        m_psBlackHole.Reset();
        m_vsPost.Reset();
        m_vsBlackHole.Reset();
        for (int i = 0; i < 5; ++i) {
            m_geoSrv[i].Reset();
            m_geoRtv[i].Reset();
            m_geoTex[i].Reset();
        }
        m_geoCacheDirty = true;
        m_bloomWideSrvB.Reset(); m_bloomWideRtvB.Reset(); m_bloomWideTexB.Reset();
        m_bloomWideSrvA.Reset(); m_bloomWideRtvA.Reset(); m_bloomWideTexA.Reset();
        m_bloomSrvB.Reset();     m_bloomRtvB.Reset();     m_bloomTexB.Reset();
        m_bloomSrvA.Reset();     m_bloomRtvA.Reset();     m_bloomTexA.Reset();
        m_sceneHdrSrv.Reset();   m_sceneHdrRtv.Reset();   m_sceneHdrTex.Reset();
        {
            std::lock_guard<std::mutex> lock(m_circleMutex);
            m_bhCircle.valid = false;
        }
        m_context = nullptr;
        m_device = nullptr;
    }

    bool HitTestSwallowDrag(float u, float v, int screenW, int screenH) const override {
        std::lock_guard<std::mutex> lock(m_circleMutex);
        if (!m_bhCircle.valid || screenW <= 0 || screenH <= 0) return false;
        float minRU = 68.0f / static_cast<float>(screenW);
        float minRV = 68.0f / static_cast<float>(screenH);
        float rU = std::max(m_bhCircle.rU, minRU);
        float rV = std::max(m_bhCircle.rV, minRV);
        float dx = (u - m_bhCircle.u) / rU;
        float dy = (v - m_bhCircle.v) / rV;
        return (dx * dx + dy * dy) <= 1.0f;
    }

    bool WantsWheel() const override { return true; }

    void OnDesktopInput(const DesktopInputEvent& ev, SceneParams& params, bool& outParamsDirty) override {
        if (ev.type == DesktopInputType::DragMove) {
            float normScale = 1.0f / std::max(400.0f, static_cast<float>(std::min(m_width, m_height)));
            m_targetYaw   = WrapAngle(m_targetYaw - static_cast<float>(ev.dxPx) * normScale * 3.1f);
            m_targetPitch = std::clamp(m_targetPitch + static_cast<float>(ev.dyPx) * normScale * 2.5f, MIN_PITCH, MAX_PITCH);
            params.Set("CamYaw", m_targetYaw);
            params.Set("CamPitch", m_targetPitch);
        } else if (ev.type == DesktopInputType::DragEnd) {
            params.Set("CamYaw", m_targetYaw);
            params.Set("CamPitch", m_targetPitch);
            outParamsDirty = true;
        } else if (ev.type == DesktopInputType::Wheel) {
            float notches = static_cast<float>(ev.wheelDelta) / 120.0f;
            m_targetZoom = std::clamp(m_targetZoom * std::pow(0.88f, notches), MIN_ZOOM, MAX_ZOOM);
            params.Set("CamZoom", m_targetZoom);
            outParamsDirty = true;
        }
    }

    void HandlePreviewArgs(const std::vector<std::wstring>& args, SceneParams& params) override {
        for (const auto& raw : args) {
            std::wstring arg = ToLowerW(raw);
            if (arg.rfind(L"--theme=", 0) == 0) {
                std::wstring v = arg.substr(8);
                if (v == L"gold" || v == L"gargantua" || v == L"0")      params.Set("Theme", 0.0f);
                else if (v == L"quasar" || v == L"blue" || v == L"1")    params.Set("Theme", 1.0f);
                else if (v == L"crimson" || v == L"void" || v == L"red" || v == L"2") params.Set("Theme", 2.0f);
            } else if (arg.rfind(L"--speed=", 0) == 0) {
                params.Set("DiskSpeed", Clamp01(static_cast<float>(_wtof(arg.substr(8).c_str()))));
            } else if (arg.rfind(L"--stars=", 0) == 0) {
                params.Set("StarDensity", Clamp01(static_cast<float>(_wtof(arg.substr(8).c_str()))));
            } else if (arg.rfind(L"--glow=", 0) == 0) {
                params.Set("GlowLevel", Clamp01(static_cast<float>(_wtof(arg.substr(7).c_str()))));
            } else if (arg.rfind(L"--yaw=", 0) == 0) {
                params.Set("CamYaw", WrapAngle(static_cast<float>(_wtof(arg.substr(6).c_str()))));
            } else if (arg.rfind(L"--pitch=", 0) == 0) {
                params.Set("CamPitch", std::clamp(static_cast<float>(_wtof(arg.substr(8).c_str())), MIN_PITCH, MAX_PITCH));
            } else if (arg.rfind(L"--zoom=", 0) == 0) {
                params.Set("CamZoom", std::clamp(static_cast<float>(_wtof(arg.substr(7).c_str())), MIN_ZOOM, MAX_ZOOM));
            } else if (arg == L"--interactive") {
                m_forceInteractive = true;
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

        cbDesc.ByteWidth = sizeof(PostCBData);
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_cbPost))) return false;

        D3D11_RASTERIZER_DESC rsNone{};
        rsNone.FillMode = D3D11_FILL_SOLID;
        rsNone.CullMode = D3D11_CULL_NONE;
        rsNone.DepthClipEnable = FALSE;
        if (FAILED(m_device->CreateRasterizerState(&rsNone, &m_rsNoCull))) return false;

        D3D11_DEPTH_STENCIL_DESC dsOff{};
        dsOff.DepthEnable = FALSE;
        dsOff.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        if (FAILED(m_device->CreateDepthStencilState(&dsOff, &m_dssNoDepth))) return false;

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
        for (int i = 0; i < 5; ++i) {
            m_geoSrv[i].Reset();
            m_geoRtv[i].Reset();
            m_geoTex[i].Reset();
        }
        m_geoCacheDirty = true;
        m_bloomSrvA.Reset();     m_bloomRtvA.Reset();     m_bloomTexA.Reset();
        m_bloomSrvB.Reset();     m_bloomRtvB.Reset();     m_bloomTexB.Reset();
        m_bloomWideSrvA.Reset(); m_bloomWideRtvA.Reset(); m_bloomWideTexA.Reset();
        m_bloomWideSrvB.Reset(); m_bloomWideRtvB.Reset(); m_bloomWideTexB.Reset();

        m_sceneWidth  = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_width * m_renderScale)));
        m_sceneHeight = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_height * m_renderScale)));
        m_bloomWidth  = std::max<uint32_t>(1, m_sceneWidth / 2);
        m_bloomHeight = std::max<uint32_t>(1, m_sceneHeight / 2);
        m_bloomWideW  = std::max<uint32_t>(1, m_bloomWidth / 2);
        m_bloomWideH  = std::max<uint32_t>(1, m_bloomHeight / 2);

        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_sceneHdrTex,   m_sceneHdrRtv,   m_sceneHdrSrv))   return false;
        for (int i = 0; i < 5; ++i) {
            if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_geoTex[i], m_geoRtv[i], m_geoSrv[i])) return false;
        }
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_bloomTexA,     m_bloomRtvA,     m_bloomSrvA))     return false;
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_bloomTexB,     m_bloomRtvB,     m_bloomSrvB))     return false;
        if (!CreateHdrTarget(m_device, m_bloomWideW, m_bloomWideH,  m_bloomWideTexA, m_bloomWideRtvA, m_bloomWideSrvA)) return false;
        if (!CreateHdrTarget(m_device, m_bloomWideW, m_bloomWideH,  m_bloomWideTexB, m_bloomWideRtvB, m_bloomWideSrvB)) return false;
        return true;
    }

    bool LoadShaders(bool forceRecompile) {
        auto p = [&](const wchar_t* name) { return m_shaderDir + L"\\" + name; };

        ComPtr<ID3D11VertexShader> vsBh, vsPost;
        ComPtr<ID3D11PixelShader> psBh, psBake, psDyn, psBright, psDown, psBlur, psComp;

        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_BH_CSO_VS_BLACKHOLE,  p(L"blackhole.hlsl"), IDR_BH_HLSL_BLACKHOLE, IDR_BH_HLSL_COMMON, "blackhole.hlsl", "VSMain",         vsBh))     return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_BH_CSO_PS_BLACKHOLE,  p(L"blackhole.hlsl"), IDR_BH_HLSL_BLACKHOLE, IDR_BH_HLSL_COMMON, "blackhole.hlsl", "PSMain",         psBh))     return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_BH_CSO_PS_BAKE,       p(L"blackhole.hlsl"), IDR_BH_HLSL_BLACKHOLE, IDR_BH_HLSL_COMMON, "blackhole.hlsl", "PSBakeGeodesic", psBake))   return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_BH_CSO_PS_DYNAMIC,    p(L"blackhole.hlsl"), IDR_BH_HLSL_BLACKHOLE, IDR_BH_HLSL_COMMON, "blackhole.hlsl", "PSDynamic",      psDyn))    return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceRecompile, IDR_BH_CSO_VS_POST,       p(L"post.hlsl"),      IDR_BH_HLSL_POST,      IDR_BH_HLSL_COMMON, "post.hlsl",      "VSMain",         vsPost))   return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_BH_CSO_PS_BRIGHTPASS, p(L"post.hlsl"),      IDR_BH_HLSL_POST,      IDR_BH_HLSL_COMMON, "post.hlsl",      "PSBrightPass",   psBright)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_BH_CSO_PS_DOWNSAMPLE, p(L"post.hlsl"),      IDR_BH_HLSL_POST,      IDR_BH_HLSL_COMMON, "post.hlsl",      "PSDownsample",   psDown))   return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_BH_CSO_PS_BLUR,       p(L"post.hlsl"),      IDR_BH_HLSL_POST,      IDR_BH_HLSL_COMMON, "post.hlsl",      "PSBlur",         psBlur))   return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceRecompile, IDR_BH_CSO_PS_COMPOSITE,  p(L"post.hlsl"),      IDR_BH_HLSL_POST,      IDR_BH_HLSL_COMMON, "post.hlsl",      "PSComposite",    psComp))   return false;

        m_vsBlackHole  = std::move(vsBh);
        m_psBlackHole  = std::move(psBh);
        m_psBake       = std::move(psBake);
        m_psDynamic    = std::move(psDyn);
        m_vsPost       = std::move(vsPost);
        m_psBrightPass = std::move(psBright);
        m_psDownsample = std::move(psDown);
        m_psBlur       = std::move(psBlur);
        m_psComposite  = std::move(psComp);
        m_geoCacheDirty = true;
        return true;
    }

    void UpdateSimulation(float dtSec, bool snapCamera) {
        float speedMult = DiskSpeedSliderToMultiplier(m_diskSpeed);
        m_diskPhaseSec += static_cast<double>(dtSec) * static_cast<double>(speedMult);

        if (snapCamera) {
            m_curYaw   = WrapAngle(m_targetYaw);
            m_curPitch = m_targetPitch;
            m_curZoom  = m_targetZoom;
        } else {
            float damp = 1.0f - std::exp(-dtSec * 10.5f);
            float yawDiff   = WrapAngle(m_targetYaw - m_curYaw);
            float pitchDiff = m_targetPitch - m_curPitch;
            float zoomDiff  = m_targetZoom  - m_curZoom;
            m_curYaw   = (std::fabs(yawDiff)   < 1e-4f) ? WrapAngle(m_targetYaw) : WrapAngle(m_curYaw + yawDiff * damp);
            m_curPitch = (std::fabs(pitchDiff) < 1e-4f) ? m_targetPitch          : (m_curPitch + pitchDiff * damp);
            m_curZoom  = (std::fabs(zoomDiff)  < 1e-4f) ? m_targetZoom           : (m_curZoom  + zoomDiff  * damp);
        }
    }

    void ComputeCamera(uint32_t w, uint32_t h,
                       std::array<float, 16>& outVp, std::array<float, 16>& outInvVp,
                       float outEye[3], float outRight[3], float outUp[3],
                       float& outAspect, float& outFovY, float& outCamDist) {
        outAspect = static_cast<float>(w) / std::max(1.0f, static_cast<float>(h));
        outFovY = CAM_FOV_Y;

        float tanHalfY = std::tan(outFovY * 0.5f);
        float tanHalfX = tanHalfY * outAspect;

        float horizFill = 0.68f + 0.16f * Smoothstep(1.35f, 0.58f, outAspect);
        float cp = std::cos(m_curPitch);
        float sp = std::sin(m_curPitch);

        float distX = DISK_FIT_HALF_W / (tanHalfX * horizFill);
        float vertSpan = std::max(6.2f, DISK_FIT_HALF_W * std::fabs(sp) * 0.92f + 2.5f);
        float distY = vertSpan / (tanHalfY * 0.72f);

        float baseDist = std::max(distX, distY);
        float camDist = std::clamp(baseDist * m_curZoom, 11.0f, 140.0f);
        outCamDist = camDist;

        outEye[0] = camDist * cp * std::sin(m_curYaw);
        outEye[1] = camDist * sp;
        outEye[2] = camDist * cp * std::cos(m_curYaw);

        const float center[3]  = {0.0f, 0.0f, 0.0f};
        const float worldUp[3] = {0.0f, 1.0f, 0.0f};

        float rollFade = Smoothstep(1.25f, 0.45f, std::fabs(m_curPitch));
        float rollRad = CINEMATIC_ROLL * rollFade;

        auto view = MatLookAtRHWithRoll(outEye, center, worldUp, rollRad, outRight, outUp);
        auto proj = MatPerspectiveRH_ZO(outFovY, outAspect, 0.25f, 300.0f);
        proj[9] = -m_taskbarShiftNdc;

        outVp = MatMul(proj, view);
        outInvVp = MatInvert(outVp);

        float cu = 0.5f, cv = 0.5f, ru = 0.5f, rv = 0.5f, uu = 0.5f, uv = 0.5f;
        float grabV = std::max(BH_GRAB_RADIUS_V, BH_GRAB_RADIUS_H * std::fabs(sp));
        ScreenEllipse next{};
        if (ProjectPoint(outVp, 0.0f, 0.0f, 0.0f, cu, cv) &&
            ProjectPoint(outVp, outRight[0] * BH_GRAB_RADIUS_H, outRight[1] * BH_GRAB_RADIUS_H, outRight[2] * BH_GRAB_RADIUS_H, ru, rv) &&
            ProjectPoint(outVp, outUp[0] * grabV, outUp[1] * grabV, outUp[2] * grabV, uu, uv)) {
            next.u = cu;
            next.v = cv;
            next.rU = std::max(0.05f, std::hypot(ru - cu, rv - cv));
            next.rV = std::max(0.06f, std::hypot(uu - cu, uv - cv));
            next.valid = true;
        }
        {
            std::lock_guard<std::mutex> lock(m_circleMutex);
            m_bhCircle = next;
        }
    }

    void RenderPasses(ID3D11RenderTargetView* targetRtv, uint32_t outW, uint32_t outH, float elapsedSec) {
        std::array<float, 16> vp{}, invVp{};
        float eye[3]{}, camRight[3]{}, camUp[3]{};
        float aspect = 1.0f, fovY = CAM_FOV_Y, camDist = 30.0f;
        ComputeCamera(outW, outH, vp, invVp, eye, camRight, camUp, aspect, fovY, camDist);

        float bloomStrength = 0.22f + 0.92f * m_glowLevel;

        auto setFrameCB = [&](uint32_t resW, uint32_t resH) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_cbFrame.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                auto* cb = static_cast<FrameCBData*>(mapped.pData);
                std::memcpy(cb->invVp, invVp.data(), sizeof(cb->invVp));
                cb->eyePosTime[0] = eye[0]; cb->eyePosTime[1] = eye[1]; cb->eyePosTime[2] = eye[2]; cb->eyePosTime[3] = elapsedSec;
                cb->camRight[0] = camRight[0]; cb->camRight[1] = camRight[1]; cb->camRight[2] = camRight[2]; cb->camRight[3] = aspect;
                cb->camUp[0] = camUp[0]; cb->camUp[1] = camUp[1]; cb->camUp[2] = camUp[2]; cb->camUp[3] = fovY;
                cb->resParams[0] = static_cast<float>(resW);
                cb->resParams[1] = static_cast<float>(resH);
                cb->resParams[2] = m_starDensity;
                cb->resParams[3] = m_glowLevel;
                cb->simParams[0] = static_cast<float>(m_diskPhaseSec);
                cb->simParams[1] = static_cast<float>(m_themeId);
                cb->simParams[2] = bloomStrength;
                cb->simParams[3] = camDist;
                m_context->Unmap(m_cbFrame.Get(), 0);
            }
        };

        auto setPostCB = [&](float stepX, float stepY, float tightW, float wideW) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_cbPost.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                auto* cb = static_cast<PostCBData*>(mapped.pData);
                cb->postParams[0] = stepX;
                cb->postParams[1] = stepY;
                cb->postParams[2] = tightW;
                cb->postParams[3] = wideW;
                m_context->Unmap(m_cbPost.Get(), 0);
            }
        };

        ID3D11Buffer* cbs[2] = {m_cbFrame.Get(), m_cbPost.Get()};
        m_context->VSSetConstantBuffers(0, 2, cbs);
        m_context->PSSetConstantBuffers(0, 2, cbs);
        ID3D11SamplerState* samps[1] = {m_samplerLinear.Get()};
        m_context->PSSetSamplers(0, 1, samps);

        m_context->RSSetState(m_rsNoCull.Get());
        m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
        m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        ID3D11ShaderResourceView* nullSrvs[5] = {};

        // Pass 1: Full-Res HDR Gravitational Black Hole
        //   - While actively orbiting/zooming: fast live geodesic shader (PSMain)
        //   - When settled (99.9% of runtime): 5-MRT 208-step exact equatorial crossing cache baked ONCE +
        //     zero-Verlet live plasma/dust pass (PSDynamic, ~0.25 ms @ 1080p!)
        {
            setFrameCB(m_sceneWidth, m_sceneHeight);
            D3D11_VIEWPORT vpScene{0, 0, static_cast<float>(m_sceneWidth), static_cast<float>(m_sceneHeight), 0, 1};
            m_context->RSSetViewports(1, &vpScene);
            m_context->VSSetShader(m_vsBlackHole.Get(), nullptr, 0);

            const bool cameraMoving = m_forceInteractive ||
                (std::fabs(WrapAngle(m_targetYaw - m_curYaw)) > 1e-4f) ||
                (std::fabs(m_targetPitch - m_curPitch)        > 1e-4f) ||
                (std::fabs(m_targetZoom  - m_curZoom)         > 1e-4f);

            if (cameraMoving) {
                m_geoCacheDirty = true;
                ID3D11RenderTargetView* rtv = m_sceneHdrRtv.Get();
                m_context->OMSetRenderTargets(1, &rtv, nullptr);
                m_context->PSSetShader(m_psBlackHole.Get(), nullptr, 0);
                m_context->Draw(3, 0);
            } else {
                const bool geoNeedsBake = m_geoCacheDirty
                    || (outW != m_geoCachedOutW)
                    || (outH != m_geoCachedOutH)
                    || (m_themeId != m_geoCachedTheme)
                    || (std::fabs(m_starDensity - m_geoCachedStarDensity) > 1e-4f)
                    || (std::fabs(WrapAngle(m_curYaw - m_geoCachedYaw))   > 1e-4f)
                    || (std::fabs(m_curPitch - m_geoCachedPitch)          > 1e-4f)
                    || (std::fabs(m_curZoom  - m_geoCachedZoom)           > 1e-4f)
                    || (std::fabs(m_taskbarShiftNdc - m_geoCachedTaskbar) > 1e-4f);

                if (geoNeedsBake) {
                    m_context->PSSetShaderResources(0, 5, nullSrvs);
                    ID3D11RenderTargetView* geoRtvs[5] = {
                        m_geoRtv[0].Get(), m_geoRtv[1].Get(), m_geoRtv[2].Get(),
                        m_geoRtv[3].Get(), m_geoRtv[4].Get()
                    };
                    m_context->OMSetRenderTargets(5, geoRtvs, nullptr);
                    m_context->PSSetShader(m_psBake.Get(), nullptr, 0);
                    m_context->Draw(3, 0);
                    m_context->OMSetRenderTargets(0, nullptr, nullptr);

                    m_geoCacheDirty        = false;
                    m_geoCachedOutW        = outW;
                    m_geoCachedOutH        = outH;
                    m_geoCachedTheme       = m_themeId;
                    m_geoCachedStarDensity = m_starDensity;
                    m_geoCachedYaw         = m_curYaw;
                    m_geoCachedPitch       = m_curPitch;
                    m_geoCachedZoom        = m_curZoom;
                    m_geoCachedTaskbar     = m_taskbarShiftNdc;
                }

                ID3D11RenderTargetView* rtv = m_sceneHdrRtv.Get();
                m_context->OMSetRenderTargets(1, &rtv, nullptr);
                ID3D11ShaderResourceView* geoSrvs[5] = {
                    m_geoSrv[0].Get(), m_geoSrv[1].Get(), m_geoSrv[2].Get(),
                    m_geoSrv[3].Get(), m_geoSrv[4].Get()
                };
                m_context->PSSetShaderResources(0, 5, geoSrvs);
                m_context->PSSetShader(m_psDynamic.Get(), nullptr, 0);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 5, nullSrvs);
            }
        }

        // Pass 2: Dual-Scale Separable HDR Bloom (Half-Res Tight + Quarter-Res Wide)
        m_context->VSSetShader(m_vsPost.Get(), nullptr, 0);
        {
            D3D11_VIEWPORT vpHalf{0, 0, static_cast<float>(m_bloomWidth), static_cast<float>(m_bloomHeight), 0, 1};
            m_context->RSSetViewports(1, &vpHalf);
            ID3D11RenderTargetView* rtvA = m_bloomRtvA.Get();
            m_context->OMSetRenderTargets(1, &rtvA, nullptr);
            ID3D11ShaderResourceView* srvScene = m_sceneHdrSrv.Get();
            m_context->PSSetShaderResources(0, 1, &srvScene);
            m_context->PSSetShader(m_psBrightPass.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 1, nullSrvs);

            m_context->PSSetShader(m_psBlur.Get(), nullptr, 0);
            {
                const float scale = 1.25f;
                ID3D11RenderTargetView* rtvB = m_bloomRtvB.Get();
                m_context->OMSetRenderTargets(1, &rtvB, nullptr);
                ID3D11ShaderResourceView* srvA = m_bloomSrvA.Get();
                m_context->PSSetShaderResources(0, 1, &srvA);
                setPostCB(scale / static_cast<float>(m_bloomWidth), 0.0f, 0.0f, 0.0f);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 1, nullSrvs);

                m_context->OMSetRenderTargets(1, &rtvA, nullptr);
                ID3D11ShaderResourceView* srvB = m_bloomSrvB.Get();
                m_context->PSSetShaderResources(0, 1, &srvB);
                setPostCB(0.0f, scale / static_cast<float>(m_bloomHeight), 0.0f, 0.0f);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 1, nullSrvs);
            }

            D3D11_VIEWPORT vpWide{0, 0, static_cast<float>(m_bloomWideW), static_cast<float>(m_bloomWideH), 0, 1};
            m_context->RSSetViewports(1, &vpWide);
            ID3D11RenderTargetView* rtvWA = m_bloomWideRtvA.Get();
            m_context->OMSetRenderTargets(1, &rtvWA, nullptr);
            ID3D11ShaderResourceView* srvHalfA = m_bloomSrvA.Get();
            m_context->PSSetShaderResources(0, 1, &srvHalfA);
            setPostCB(0.5f / static_cast<float>(m_bloomWidth), 0.5f / static_cast<float>(m_bloomHeight), 0.0f, 0.0f);
            m_context->PSSetShader(m_psDownsample.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 1, nullSrvs);

            const float wideScales[2] = {1.50f, 2.90f};
            m_context->PSSetShader(m_psBlur.Get(), nullptr, 0);
            for (float scale : wideScales) {
                ID3D11RenderTargetView* rtvWB = m_bloomWideRtvB.Get();
                m_context->OMSetRenderTargets(1, &rtvWB, nullptr);
                ID3D11ShaderResourceView* srvWA = m_bloomWideSrvA.Get();
                m_context->PSSetShaderResources(0, 1, &srvWA);
                setPostCB(scale / static_cast<float>(m_bloomWideW), 0.0f, 0.0f, 0.0f);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 1, nullSrvs);

                m_context->OMSetRenderTargets(1, &rtvWA, nullptr);
                ID3D11ShaderResourceView* srvWB = m_bloomWideSrvB.Get();
                m_context->PSSetShaderResources(0, 1, &srvWB);
                setPostCB(0.0f, scale / static_cast<float>(m_bloomWideH), 0.0f, 0.0f);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 1, nullSrvs);
            }
        }

        // Pass 3: Final ACES Filmic Composite + IGN Dither -> BackBuffer
        {
            setFrameCB(outW, outH);
            setPostCB(0.0f, 0.0f, 0.36f, 0.38f);
            D3D11_VIEWPORT vpOut{0, 0, static_cast<float>(outW), static_cast<float>(outH), 0, 1};
            m_context->OMSetRenderTargets(1, &targetRtv, nullptr);
            m_context->RSSetViewports(1, &vpOut);

            ID3D11ShaderResourceView* srvs[3] = {m_sceneHdrSrv.Get(), m_bloomSrvA.Get(), m_bloomWideSrvA.Get()};
            m_context->PSSetShaderResources(0, 3, srvs);
            m_context->PSSetShader(m_psComposite.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 3, nullSrvs);
        }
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
    uint32_t m_bloomWideW = 1;
    uint32_t m_bloomWideH = 1;
    float m_renderScale = 1.0f;
    float m_taskbarShiftNdc = 0.044f;

    float m_diskSpeed = 0.50f;
    float m_starDensity = 0.62f;
    float m_glowLevel = 0.62f;
    int   m_themeId = 0;

    float m_targetYaw   = CAM_DEFAULT_YAW;
    float m_targetPitch = CAM_DEFAULT_PITCH;
    float m_targetZoom  = CAM_DEFAULT_ZOOM;
    float m_curYaw      = CAM_DEFAULT_YAW;
    float m_curPitch    = CAM_DEFAULT_PITCH;
    float m_curZoom     = CAM_DEFAULT_ZOOM;
    double m_diskPhaseSec = 0.0;

    mutable std::mutex m_circleMutex;
    ScreenEllipse m_bhCircle{};

    ComPtr<ID3D11Texture2D>          m_sceneHdrTex;
    ComPtr<ID3D11RenderTargetView>   m_sceneHdrRtv;
    ComPtr<ID3D11ShaderResourceView> m_sceneHdrSrv;

    ComPtr<ID3D11Texture2D>          m_geoTex[5];
    ComPtr<ID3D11RenderTargetView>   m_geoRtv[5];
    ComPtr<ID3D11ShaderResourceView> m_geoSrv[5];
    bool     m_geoCacheDirty        = true;
    uint32_t m_geoCachedOutW        = 0;
    uint32_t m_geoCachedOutH        = 0;
    int      m_geoCachedTheme       = -1;
    float    m_geoCachedStarDensity = -1.0f;
    float    m_geoCachedYaw         = 0.0f;
    float    m_geoCachedPitch       = 0.0f;
    float    m_geoCachedZoom        = 0.0f;
    float    m_geoCachedTaskbar     = 0.0f;
    bool     m_forceInteractive     = false;

    ComPtr<ID3D11Texture2D>          m_bloomTexA, m_bloomTexB;
    ComPtr<ID3D11RenderTargetView>   m_bloomRtvA, m_bloomRtvB;
    ComPtr<ID3D11ShaderResourceView> m_bloomSrvA, m_bloomSrvB;

    ComPtr<ID3D11Texture2D>          m_bloomWideTexA, m_bloomWideTexB;
    ComPtr<ID3D11RenderTargetView>   m_bloomWideRtvA, m_bloomWideRtvB;
    ComPtr<ID3D11ShaderResourceView> m_bloomWideSrvA, m_bloomWideSrvB;

    ComPtr<ID3D11VertexShader> m_vsBlackHole, m_vsPost;
    ComPtr<ID3D11PixelShader>  m_psBlackHole, m_psBake, m_psDynamic;
    ComPtr<ID3D11PixelShader>  m_psBrightPass, m_psDownsample, m_psBlur, m_psComposite;

    ComPtr<ID3D11Buffer>            m_cbFrame;
    ComPtr<ID3D11Buffer>            m_cbPost;
    ComPtr<ID3D11RasterizerState>   m_rsNoCull;
    ComPtr<ID3D11DepthStencilState> m_dssNoDepth;
    ComPtr<ID3D11SamplerState>      m_samplerLinear;
};

} // namespace

std::unique_ptr<IWallpaperScene> CreateBlackHoleScene() {
    return std::make_unique<BlackHoleScene>();
}

} // namespace suite

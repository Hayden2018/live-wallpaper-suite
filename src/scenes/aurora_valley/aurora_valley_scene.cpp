// scenes/aurora_valley/aurora_valley_scene.cpp
// Ported Aurora Borealis Alpine Valley & Glacial River (v4) plugin scene for LiveWallpaperSuite:
//   - Build-time precompiled /O3 DXBC (.cso) shaders -> instant startup
//   - 3-MRT static 3D glacial valley G-buffer cache baked ONCE on Init / Resize / Taskbar change:
//       towering snow-mantled stratified massif, dense 4-step binary-refined snow-dusted
//       spruce forest, 12-step cast moonlight shadows, S-curve glacial river geometry, and
//       12-step spruce-bank reflection silhouettes
//   - Ultra-fast 60 FPS dynamic passes (<1.4ms GPU @ 1080p):
//       512x256 aurora envmap, occluded-pixel early-out sky+stars+aurora, live directional
//       aurora skylight bounce, animated glassy S-curve river reflections, drifting low-lying
//       valley mist ribbons, dual-stage Gaussian bloom, ACES + IGN dithering
//   - 3 Palettes (Nordic Emerald / Polar Violet / Solar Storm) & bare-sky-only single-click excitation

#include "core/d3d_utils.h"
#include "core/desktop_host.h"
#include "core/wallpaper_scene.h"
#include "scenes/aurora_valley/resources.h"
#include "scenes/scene_registry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

constexpr size_t   AURORA_MAX_EXCITES = 4;
constexpr uint32_t AURORA_SKY_ENV_W   = 256;
constexpr uint32_t AURORA_SKY_ENV_H   = 128;

struct alignas(16) AuroraFrameCB {
    float resTime[4];    // x=width, y=height, z=aspect, w=simTime
    float frameInfo[4];  // x=realTime, y=focalLen, z=panBlend, w=taskbarFrac
    float camPos[4];
    float camRight[4];
    float camUp[4];
    float camFwd[4];
    float visualA[4];    // x=auroraIntensity, y=auroraSpeedMult, z=starDensity, w=valleyMist
    float visualB[4];    // x=paletteId, y=bloomStrength, z=exposure, w=0
    float blurParams[4]; // xy=blurStepUV, zw=0
    float exciteData[AURORA_MAX_EXCITES][4]; // xy=(az, el), z=ageSec, w=strength
};

float AuroraSpeedSliderToMultiplier(float t) {
    float c = Clamp01(t);
    if (c <= 0.5f) {
        return 0.15f * std::pow(1.0f / 0.15f, c / 0.5f);
    }
    return std::pow(3.5f, (c - 0.5f) / 0.5f);
}

void Norm3Arr(float v[3]) {
    float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-6f) {
        v[0] /= l; v[1] /= l; v[2] /= l;
    } else {
        v[0] = 0.0f; v[1] = 0.0f; v[2] = -1.0f;
    }
}

// Mirrors shaders/aurora_valley/valley_scene.hlsl U-shaped valley massif bounds for bare-sky click validation
float ApproxMountainEnvelopeCpu(float x, float z) {
    auto gauss = [&](float cx, float cz, float rx, float rz, float amp) {
        float dx = (x - cx) / rx;
        float dz = (z - cz) / rz;
        return amp * std::exp(-(dx * dx + dz * dz));
    };
    float leftWallDist = -(x + 9.2f + 0.14f * z);
    float leftRidge = 6.2f * Smoothstep(0.0f, 17.5f, leftWallDist) * Smoothstep(4.0f, -10.0f, z) * Smoothstep(-52.0f, -20.0f, z);
    float mPassLeft  = gauss(-20.5f, -44.0f,  9.2f, 10.0f,  9.8f);
    float mPassBack  = gauss( -8.8f, -62.0f,  9.8f, 11.5f,  8.2f);
    float mFarLeft32 = gauss(-30.0f, -28.0f, 12.0f, 12.0f, 10.8f) + gauss(-44.0f, -18.0f, 13.0f, 12.5f, 9.6f);

    float rightZoneZ = Smoothstep(-10.0f, -22.5f, z);
    float rightFlankX = x - (2.8f - 0.22f * (z + 26.0f));
    float rightBaseFlank = 6.8f * Smoothstep(1.5f, 16.5f, rightFlankX) * rightZoneZ * Smoothstep(-56.0f, -34.0f, z);
    float mRightP1   = gauss(  1.0f, -44.5f,  6.8f,  7.8f, 11.8f);
    float mRightP2   = gauss(  7.2f, -36.5f,  7.4f,  7.8f, 14.2f);
    float mRightHero = gauss( 15.8f, -30.0f,  9.2f,  8.2f, 18.0f);
    float mRightWall = gauss( 27.5f, -26.0f, 10.2f,  8.2f, 18.6f);
    float mFarRight  = gauss( 41.0f, -21.0f, 12.0f,  9.5f, 16.5f);

    float peakEnv = std::max({leftRidge, mPassLeft, mPassBack, mFarLeft32,
                              rightBaseFlank, mRightP1, mRightP2, mRightHero, mRightWall, mFarRight});
    return std::max(2.1f, peakEnv * 0.90f);
}

std::wstring ToLowerW(std::wstring s) {
    for (wchar_t& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}

class AuroraValleyScene final : public IWallpaperScene {
public:
    AuroraValleyScene() {
        m_desc.id = SceneId::AuroraValley;
        m_desc.key = "aurora_valley";
        m_desc.shortLabel = L"Aurora Valley";
        m_desc.displayName = L"Aurora Valley";
        m_desc.interactionHint = L"Click night sky to excite aurora";

        m_desc.controls.push_back(ControlSpec::MakePillGroup(
            "Palette", L"Aurora Palette", 0,
            {
                PillOption{L"Nordic Emerald", true, 0.24f, 0.90f, 0.62f},
                PillOption{L"Polar Violet",   true, 0.68f, 0.42f, 0.96f},
                PillOption{L"Solar Storm",    true, 0.96f, 0.36f, 0.56f}
            }, 0));

        m_desc.controls.push_back(ControlSpec::MakeSlider(
            "AuroraIntensity", L"Aurora Intensity", 0.74f, false, 0));

        m_desc.controls.push_back(ControlSpec::MakeSlider(
            "AuroraSpeed", L"Aurora Speed", 0.50f, true, 0, {},
            [](float v, const SceneParams&) -> std::wstring {
                float mult = AuroraSpeedSliderToMultiplier(v);
                wchar_t buf[32]{};
                swprintf_s(buf, L"%.2fx", mult);
                return buf;
            }));

        m_desc.controls.push_back(ControlSpec::MakeSlider(
            "StarDensity", L"Star Density", 0.70f, false, 0));

        m_desc.controls.push_back(ControlSpec::MakeSlider(
            "ValleyMist", L"Valley Mist", 0.45f, false, 0, {},
            [](float v, const SceneParams&) -> std::wstring {
                if (v < 0.02f) return L"Clear";
                wchar_t buf[32]{};
                swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(Clamp01(v) * 100.0f)));
                return buf;
            }));
    }

    ~AuroraValleyScene() override { Shutdown(); }

    const SceneDescriptor& Descriptor() const override { return m_desc; }

    bool Init(const SceneInitContext& ctx, const SceneParams& initialParams) override {
        Shutdown();

        m_device = ctx.device;
        m_context = ctx.context;
        m_width = std::max<uint32_t>(1, ctx.width);
        m_height = std::max<uint32_t>(1, ctx.height);
        m_renderScale = std::clamp(ctx.renderScale, 0.25f, 1.0f);
        m_taskbarOffsetFrac = std::clamp(ctx.taskbarOffsetNdc, -0.14f, 0.14f);
        m_shaderDir = ctx.shaderDir;
        m_simTime = 18.0;
        m_valleyCacheDirty = true;
        m_starCacheDirty = true;
        ResetExcites();

        if (!m_device || !m_context) return false;
        if (!CreateSharedStates()) return false;
        if (!CreateOffscreenTargets()) return false;
        if (!LoadShaders(false)) return false;

        ApplyParams(initialParams, false);
        return true;
    }

    bool Resize(uint32_t width, uint32_t height, float /*taskbarBottomFrac*/, float taskbarOffsetNdc) override {
        if (width == 0 || height == 0) return true;
        float clampedTb = std::clamp(taskbarOffsetNdc, -0.14f, 0.14f);
        bool tbChanged = (std::fabs(clampedTb - m_taskbarOffsetFrac) > 1e-4f);
        m_taskbarOffsetFrac = clampedTb;

        if (width == m_width && height == m_height && m_valleyBaseTex) {
            if (tbChanged) {
                m_valleyCacheDirty = true;
                m_starCacheDirty = true;
            }
            return true;
        }
        m_width = width;
        m_height = height;
        return CreateOffscreenTargets();
    }

    bool ReloadShaders() override {
        return LoadShaders(true);
    }

    void ApplyParams(const SceneParams& params, bool /*audioSystemPaused*/) override {
        float newStars = Clamp01(params.Get("StarDensity", 0.70f));
        if (std::fabs(newStars - m_starDensity) > 1e-4f) {
            m_starCacheDirty = true;
        }
        m_auroraIntensity = Clamp01(params.Get("AuroraIntensity", 0.74f));
        m_auroraSpeed     = Clamp01(params.Get("AuroraSpeed", 0.50f));
        m_starDensity     = newStars;
        m_valleyMist      = Clamp01(params.Get("ValleyMist", 0.45f));
        m_palette         = std::clamp(params.GetInt("Palette", 0), 0, 2);
    }

    void OnReset(SceneParams& /*params*/) override {
        ResetExcites();
    }

    void StepSimulation(float dtSec) override {
        float speedMult = AuroraSpeedSliderToMultiplier(m_auroraSpeed);
        m_simTime += static_cast<double>(dtSec) * static_cast<double>(speedMult);
        for (auto& ex : m_excites) {
            if (ex.strength > 0.001f) {
                ex.age += dtSec;
                if (ex.age > 5.6f) ex.strength = 0.0f;
            }
        }
    }

    void UpdateAndRender(ID3D11RenderTargetView* backBufferRtv,
                         uint32_t outW, uint32_t outH,
                         float dtSec, float elapsedSec) override {
        if (!m_context || !backBufferRtv || !m_vsFullscreen) return;

        StepSimulation(dtSec);

        CameraFrame cam = ComputeCameraFrame(outW, outH);

        AuroraFrameCB cb{};
        cb.resTime[0] = static_cast<float>(m_sceneWidth);
        cb.resTime[1] = static_cast<float>(m_sceneHeight);
        cb.resTime[2] = cam.aspect;
        cb.resTime[3] = static_cast<float>(m_simTime);

        cb.frameInfo[0] = elapsedSec;
        cb.frameInfo[1] = cam.focalLen;
        cb.frameInfo[2] = cam.panBlend;
        cb.frameInfo[3] = m_taskbarOffsetFrac;

        for (int k = 0; k < 3; ++k) {
            cb.camPos[k]   = cam.pos[k];
            cb.camRight[k] = cam.right[k];
            cb.camUp[k]    = cam.up[k];
            cb.camFwd[k]   = cam.fwd[k];
        }

        cb.visualA[0] = m_auroraIntensity;
        cb.visualA[1] = AuroraSpeedSliderToMultiplier(m_auroraSpeed);
        cb.visualA[2] = m_starDensity;
        cb.visualA[3] = m_valleyMist;

        cb.visualB[0] = static_cast<float>(m_palette);
        cb.visualB[1] = 0.36f + 0.20f * m_auroraIntensity;
        cb.visualB[2] = 0.94f;
        cb.visualB[3] = 0.0f;

        for (size_t i = 0; i < AURORA_MAX_EXCITES; ++i) {
            cb.exciteData[i][0] = m_excites[i].az;
            cb.exciteData[i][1] = m_excites[i].el;
            cb.exciteData[i][2] = m_excites[i].age;
            cb.exciteData[i][3] = m_excites[i].strength;
        }

        auto uploadCB = [&](float blurDx, float blurDy) {
            cb.blurParams[0] = blurDx;
            cb.blurParams[1] = blurDy;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_cbFrame.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &cb, sizeof(cb));
                m_context->Unmap(m_cbFrame.Get(), 0);
            }
        };

        ID3D11ShaderResourceView* nullSrvs[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
        ID3D11RenderTargetView* nullRtvs[3] = {nullptr, nullptr, nullptr};
        ID3D11Buffer* cbs[1] = {m_cbFrame.Get()};
        ID3D11SamplerState* samps[1] = {m_samplerLinear.Get()};

        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->RSSetState(m_rsNoCull.Get());
        m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
        m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        m_context->VSSetShader(m_vsFullscreen.Get(), nullptr, 0);
        m_context->PSSetConstantBuffers(0, 1, cbs);
        m_context->PSSetSamplers(0, 1, samps);

        D3D11_VIEWPORT vpEnv{0.0f, 0.0f, static_cast<float>(AURORA_SKY_ENV_W), static_cast<float>(AURORA_SKY_ENV_H), 0.0f, 1.0f};
        D3D11_VIEWPORT vpScene{0.0f, 0.0f, static_cast<float>(m_sceneWidth), static_cast<float>(m_sceneHeight), 0.0f, 1.0f};
        D3D11_VIEWPORT vpHalf{0.0f, 0.0f, static_cast<float>(m_bloomWidth), static_cast<float>(m_bloomHeight), 0.0f, 1.0f};
        D3D11_VIEWPORT vpOut{0.0f, 0.0f, static_cast<float>(outW), static_cast<float>(outH), 0.0f, 1.0f};

        uploadCB(0.0f, 0.0f);
        m_context->PSSetShaderResources(0, 6, nullSrvs);

        // Pass 0a (ONE-TIME CACHE BAKE): 3-MRT static 3D glacial valley + spruce forest + river geometry
        if (m_valleyCacheDirty) {
            m_context->RSSetViewports(1, &vpScene);
            ID3D11RenderTargetView* rtvBake[3] = {m_valleyBaseRtv.Get(), m_valleyBounceRtv.Get(), m_valleyMetaRtv.Get()};
            m_context->OMSetRenderTargets(3, rtvBake, nullptr);
            m_context->PSSetShader(m_psValleyBake.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->OMSetRenderTargets(3, nullRtvs, nullptr);
            m_valleyCacheDirty = false;
            m_starCacheDirty = true;
        }

        // Pass 0b (ONE-TIME STARFIELD CACHE): Full-res native pinpoint stars + Milky Way
        if (m_starCacheDirty) {
            m_context->RSSetViewports(1, &vpScene);
            ID3D11RenderTargetView* rtvStar[1] = {m_starCacheRtv.Get()};
            m_context->OMSetRenderTargets(1, rtvStar, nullptr);
            ID3D11ShaderResourceView* srvMeta[1] = {m_valleyMetaSrv.Get()};
            m_context->PSSetShaderResources(0, 1, srvMeta);
            m_context->PSSetShader(m_psStarCache.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 6, nullSrvs);
            m_starCacheDirty = false;
        }

        // Pass 1a: 256x128 panoramic sky+aurora envmap (18 steps -> live snow/tree bounce & river refl)
        m_context->RSSetViewports(1, &vpEnv);
        ID3D11RenderTargetView* rtvEnv[1] = {m_skyEnvRtv.Get()};
        m_context->OMSetRenderTargets(1, rtvEnv, nullptr);
        m_context->PSSetShader(m_psSkyEnv.Get(), nullptr, 0);
        m_context->Draw(3, 0);

        // Pass 1b: Half-res (960x540) smooth volumetric aurora (32 steps, 2px ridge-bleed early-out)
        m_context->RSSetViewports(1, &vpHalf);
        ID3D11RenderTargetView* rtvAurora[1] = {m_auroraHalfRtv.Get()};
        m_context->OMSetRenderTargets(1, rtvAurora, nullptr);
        ID3D11ShaderResourceView* srvMeta[1] = {m_valleyMetaSrv.Get()};
        m_context->PSSetShaderResources(0, 1, srvMeta);
        m_context->PSSetShader(m_psAuroraHalf.Get(), nullptr, 0);
        m_context->Draw(3, 0);

        // Pass 2: Dynamic Valley Composite (native crisp stars + bilinear aurora + live bounce + river + 3-step mist)
        m_context->PSSetShaderResources(0, 6, nullSrvs);
        m_context->RSSetViewports(1, &vpScene);
        ID3D11RenderTargetView* rtvScene[1] = {m_sceneHdrRtv.Get()};
        m_context->OMSetRenderTargets(1, rtvScene, nullptr);
        ID3D11ShaderResourceView* srvsDyn[6] = {
            m_starCacheSrv.Get(), m_skyEnvSrv.Get(),
            m_valleyBaseSrv.Get(), m_valleyBounceSrv.Get(), m_valleyMetaSrv.Get(),
            m_auroraHalfSrv.Get()
        };
        m_context->PSSetShaderResources(0, 6, srvsDyn);
        m_context->PSSetShader(m_psValleyDyn.Get(), nullptr, 0);
        m_context->Draw(3, 0);

        // Pass 3: Half-res HDR Bright-Pass
        m_context->PSSetShaderResources(0, 6, nullSrvs);
        m_context->RSSetViewports(1, &vpHalf);
        ID3D11RenderTargetView* rtvBloomA[1] = {m_bloomRtvA.Get()};
        m_context->OMSetRenderTargets(1, rtvBloomA, nullptr);
        ID3D11ShaderResourceView* srvScene[1] = {m_sceneHdrSrv.Get()};
        m_context->PSSetShaderResources(0, 1, srvScene);
        m_context->PSSetShader(m_psBrightPass.Get(), nullptr, 0);
        m_context->Draw(3, 0);

        // Pass 4a-b: Wide separable 9-tap Gaussian bloom (single lean H+V pass at half-res)
        const float invBW = 1.0f / static_cast<float>(std::max<uint32_t>(1, m_bloomWidth));
        const float invBH = 1.0f / static_cast<float>(std::max<uint32_t>(1, m_bloomHeight));
        ID3D11RenderTargetView* rtvBloomB[1] = {m_bloomRtvB.Get()};
        ID3D11ShaderResourceView* srvBloomA[1] = {m_bloomSrvA.Get()};
        ID3D11ShaderResourceView* srvBloomB[1] = {m_bloomSrvB.Get()};

        m_context->PSSetShader(m_psBlur.Get(), nullptr, 0);

        uploadCB(invBW * 2.15f, 0.0f);
        m_context->PSSetShaderResources(0, 6, nullSrvs);
        m_context->OMSetRenderTargets(1, rtvBloomB, nullptr);
        m_context->PSSetShaderResources(0, 1, srvBloomA);
        m_context->Draw(3, 0);

        uploadCB(0.0f, invBH * 2.15f);
        m_context->PSSetShaderResources(0, 6, nullSrvs);
        m_context->OMSetRenderTargets(1, rtvBloomA, nullptr);
        m_context->PSSetShaderResources(0, 1, srvBloomB);
        m_context->Draw(3, 0);

        // Pass 5: Final ACES Filmic Composite + IGN Dither -> backBufferRtv
        m_context->PSSetShaderResources(0, 6, nullSrvs);
        m_context->RSSetViewports(1, &vpOut);
        ID3D11RenderTargetView* rtvOut[1] = {backBufferRtv};
        m_context->OMSetRenderTargets(1, rtvOut, nullptr);
        ID3D11ShaderResourceView* srvsFinal[2] = {m_sceneHdrSrv.Get(), m_bloomSrvA.Get()};
        m_context->PSSetShaderResources(0, 2, srvsFinal);
        m_context->PSSetShader(m_psComposite.Get(), nullptr, 0);
        m_context->Draw(3, 0);

        m_context->PSSetShaderResources(0, 6, nullSrvs);
    }

    void OnDesktopInput(const DesktopInputEvent& ev, SceneParams& /*params*/, bool& /*outParamsDirty*/) override {
        if (ev.type == DesktopInputType::Click) {
            TryTriggerSkyExcite(ev.u, ev.v, 1.0f);
        }
    }

    void HandlePreviewArgs(const std::vector<std::wstring>& args, SceneParams& params) override {
        for (const auto& raw : args) {
            std::wstring lower = ToLowerW(raw);
            if (lower.rfind(L"--palette=", 0) == 0) {
                std::wstring val = lower.substr(10);
                if (val == L"emerald" || val == L"0") params.Set("Palette", 0.0f);
                else if (val == L"violet" || val == L"1") params.Set("Palette", 1.0f);
                else if (val == L"storm" || val == L"2") params.Set("Palette", 2.0f);
            } else if (lower.rfind(L"--mist=", 0) == 0) {
                params.Set("ValleyMist", Clamp01(static_cast<float>(_wtof(lower.c_str() + 7))));
            } else if (lower == L"--demo-excite") {
                if (TryTriggerSkyExcite(0.54f, 0.22f, 1.15f)) {
                    m_excites[(m_nextExciteSlot + AURORA_MAX_EXCITES - 1) % AURORA_MAX_EXCITES].age = 0.55f;
                }
            }
        }
    }

    void Shutdown() override {
        if (m_context) {
            ID3D11ShaderResourceView* nullSrvs[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
            m_context->PSSetShaderResources(0, 6, nullSrvs);
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
        }
        m_samplerLinear.Reset();
        m_dssNoDepth.Reset();
        m_rsNoCull.Reset();
        m_cbFrame.Reset();
        m_psComposite.Reset();
        m_psBlur.Reset();
        m_psBrightPass.Reset();
        m_psValleyDyn.Reset();
        m_psValleyBake.Reset();
        m_psAuroraHalf.Reset();
        m_psStarCache.Reset();
        m_psSkyEnv.Reset();
        m_vsFullscreen.Reset();
        m_valleyMetaSrv.Reset();   m_valleyMetaRtv.Reset();   m_valleyMetaTex.Reset();
        m_valleyBounceSrv.Reset(); m_valleyBounceRtv.Reset(); m_valleyBounceTex.Reset();
        m_valleyBaseSrv.Reset();   m_valleyBaseRtv.Reset();   m_valleyBaseTex.Reset();
        m_bloomSrvB.Reset();       m_bloomRtvB.Reset();       m_bloomTexB.Reset();
        m_bloomSrvA.Reset();       m_bloomRtvA.Reset();       m_bloomTexA.Reset();
        m_sceneHdrSrv.Reset();     m_sceneHdrRtv.Reset();     m_sceneHdrTex.Reset();
        m_auroraHalfSrv.Reset();   m_auroraHalfRtv.Reset();   m_auroraHalfTex.Reset();
        m_starCacheSrv.Reset();    m_starCacheRtv.Reset();    m_starCacheTex.Reset();
        m_skyEnvSrv.Reset();       m_skyEnvRtv.Reset();       m_skyEnvTex.Reset();
        m_context = nullptr;
        m_device = nullptr;
    }

private:
    struct ExcitePulse {
        float az = 0.0f;
        float el = 0.35f;
        float age = 99.0f;
        float strength = 0.0f;
    };

    struct CameraFrame {
        float pos[3]{};
        float right[3]{};
        float up[3]{};
        float fwd[3]{};
        float focalLen = 1.32f;
        float panBlend = 0.0f;
        float aspect = 1.7778f;
    };

    void ResetExcites() {
        for (auto& ex : m_excites) { ex.age = 99.0f; ex.strength = 0.0f; }
        m_nextExciteSlot = 0;
    }

    bool CreateSharedStates() {
        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.ByteWidth = sizeof(AuroraFrameCB);
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_cbFrame))) return false;

        D3D11_RASTERIZER_DESC rsNone{};
        rsNone.FillMode = D3D11_FILL_SOLID;
        rsNone.CullMode = D3D11_CULL_NONE;
        rsNone.DepthClipEnable = TRUE;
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
        sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampDesc.MinLOD = 0.0f;
        sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(m_device->CreateSamplerState(&sampDesc, &m_samplerLinear))) return false;

        return true;
    }

    bool CreateOffscreenTargets() {
        m_valleyBaseSrv.Reset();   m_valleyBaseRtv.Reset();   m_valleyBaseTex.Reset();
        m_valleyBounceSrv.Reset(); m_valleyBounceRtv.Reset(); m_valleyBounceTex.Reset();
        m_valleyMetaSrv.Reset();   m_valleyMetaRtv.Reset();   m_valleyMetaTex.Reset();
        m_skyEnvSrv.Reset();       m_skyEnvRtv.Reset();       m_skyEnvTex.Reset();
        m_starCacheSrv.Reset();    m_starCacheRtv.Reset();    m_starCacheTex.Reset();
        m_auroraHalfSrv.Reset();   m_auroraHalfRtv.Reset();   m_auroraHalfTex.Reset();
        m_sceneHdrSrv.Reset();     m_sceneHdrRtv.Reset();     m_sceneHdrTex.Reset();
        m_bloomSrvA.Reset();       m_bloomRtvA.Reset();       m_bloomTexA.Reset();
        m_bloomSrvB.Reset();       m_bloomRtvB.Reset();       m_bloomTexB.Reset();

        m_sceneWidth  = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_width * m_renderScale)));
        m_sceneHeight = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_height * m_renderScale)));
        m_bloomWidth  = std::max<uint32_t>(1, m_sceneWidth / 2);
        m_bloomHeight = std::max<uint32_t>(1, m_sceneHeight / 2);

        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_valleyBaseTex,   m_valleyBaseRtv,   m_valleyBaseSrv))   return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_valleyBounceTex, m_valleyBounceRtv, m_valleyBounceSrv)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_valleyMetaTex,   m_valleyMetaRtv,   m_valleyMetaSrv))   return false;
        if (!CreateHdrTarget(m_device, AURORA_SKY_ENV_W, AURORA_SKY_ENV_H, m_skyEnvTex, m_skyEnvRtv, m_skyEnvSrv)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_starCacheTex, m_starCacheRtv, m_starCacheSrv)) return false;
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_auroraHalfTex, m_auroraHalfRtv, m_auroraHalfSrv)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_sceneHdrTex, m_sceneHdrRtv, m_sceneHdrSrv)) return false;
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_bloomTexA, m_bloomRtvA, m_bloomSrvA)) return false;
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_bloomTexB, m_bloomRtvB, m_bloomSrvB)) return false;

        m_valleyCacheDirty = true;
        m_starCacheDirty = true;
        return true;
    }

    bool LoadShaders(bool forceLiveDiskCompile) {
        const std::wstring skyPath    = m_shaderDir + L"\\aurora_sky.hlsl";
        const std::wstring valleyPath = m_shaderDir + L"\\valley_scene.hlsl";
        const std::wstring postPath   = m_shaderDir + L"\\post.hlsl";

        ComPtr<ID3D11VertexShader> newVs;
        ComPtr<ID3D11PixelShader> newPsEnv, newPsStar, newPsAuroraHalf, newPsBake, newPsDyn, newPsBright, newPsBlur, newPsComp;

        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_AURORA_CSO_VS_FULLSCREEN,  postPath,   IDR_AURORA_HLSL_POST,   IDR_AURORA_HLSL_COMMON, "post.hlsl",         "VSMain",           newVs))           return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_AURORA_CSO_PS_SKY_ENV,     skyPath,    IDR_AURORA_HLSL_SKY,    IDR_AURORA_HLSL_COMMON, "aurora_sky.hlsl",   "PSMainEnv",        newPsEnv))        return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_AURORA_CSO_PS_STAR_CACHE,  skyPath,    IDR_AURORA_HLSL_SKY,    IDR_AURORA_HLSL_COMMON, "aurora_sky.hlsl",   "PSMainStarCache",  newPsStar))       return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_AURORA_CSO_PS_AURORA_HALF, skyPath,    IDR_AURORA_HLSL_SKY,    IDR_AURORA_HLSL_COMMON, "aurora_sky.hlsl",   "PSMainAuroraHalf", newPsAuroraHalf)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_AURORA_CSO_PS_VALLEY_BAKE, valleyPath, IDR_AURORA_HLSL_VALLEY, IDR_AURORA_HLSL_COMMON, "valley_scene.hlsl", "PSMainBake",       newPsBake))       return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_AURORA_CSO_PS_VALLEY_DYN,  valleyPath, IDR_AURORA_HLSL_VALLEY, IDR_AURORA_HLSL_COMMON, "valley_scene.hlsl", "PSMainDynamic",    newPsDyn))        return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_AURORA_CSO_PS_BRIGHTPASS,  postPath,   IDR_AURORA_HLSL_POST,   IDR_AURORA_HLSL_COMMON, "post.hlsl",         "PSBrightPass",     newPsBright))     return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_AURORA_CSO_PS_BLUR,        postPath,   IDR_AURORA_HLSL_POST,   IDR_AURORA_HLSL_COMMON, "post.hlsl",         "PSBlur",           newPsBlur))       return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_AURORA_CSO_PS_COMPOSITE,   postPath,   IDR_AURORA_HLSL_POST,   IDR_AURORA_HLSL_COMMON, "post.hlsl",         "PSComposite",      newPsComp))       return false;

        m_vsFullscreen = std::move(newVs);
        m_psSkyEnv     = std::move(newPsEnv);
        m_psStarCache  = std::move(newPsStar);
        m_psAuroraHalf = std::move(newPsAuroraHalf);
        m_psValleyBake = std::move(newPsBake);
        m_psValleyDyn  = std::move(newPsDyn);
        m_psBrightPass = std::move(newPsBright);
        m_psBlur       = std::move(newPsBlur);
        m_psComposite  = std::move(newPsComp);
        m_valleyCacheDirty = true;
        m_starCacheDirty = true;
        return true;
    }

    CameraFrame ComputeCameraFrame(uint32_t w, uint32_t h) const {
        CameraFrame cam{};
        cam.aspect = static_cast<float>(std::max<uint32_t>(1, w)) / static_cast<float>(std::max<uint32_t>(1, h));

        float portraitT  = 1.0f - Smoothstep(0.54f, 1.25f, cam.aspect);
        float ultrawideT = Smoothstep(1.95f, 3.45f, cam.aspect);

        cam.pos[0] = -0.75f + 1.05f * portraitT - 0.15f * ultrawideT;
        cam.pos[1] =  4.95f + 0.45f * portraitT - 0.10f * ultrawideT;
        cam.pos[2] = 11.90f + 0.90f * portraitT - 0.35f * ultrawideT;

        float yaw   = -0.025f + 0.055f * portraitT;
        float pitch = -0.068f - 0.015f * portraitT + 0.012f * ultrawideT - m_taskbarOffsetFrac * 0.58f;

        float cp = std::cos(pitch), sp = std::sin(pitch);
        float cy = std::cos(yaw),   sy = std::sin(yaw);

        cam.fwd[0] = sy * cp;
        cam.fwd[1] = sp;
        cam.fwd[2] = -cy * cp;
        Norm3Arr(cam.fwd);

        cam.right[0] = -cam.fwd[2];
        cam.right[1] = 0.0f;
        cam.right[2] = cam.fwd[0];
        Norm3Arr(cam.right);

        cam.up[0] = cam.right[1] * cam.fwd[2] - cam.right[2] * cam.fwd[1];
        cam.up[1] = cam.right[2] * cam.fwd[0] - cam.right[0] * cam.fwd[2];
        cam.up[2] = cam.right[0] * cam.fwd[1] - cam.right[1] * cam.fwd[0];
        Norm3Arr(cam.up);

        cam.focalLen = 1.32f - 0.38f * portraitT + 0.06f * ultrawideT;
        cam.panBlend = 0.80f * Smoothstep(1.90f, 3.30f, cam.aspect);
        return cam;
    }

    void ComputeRayForUV(const CameraFrame& cam, float u, float v, float outRd[3]) const {
        float px = (u - 0.5f) * 2.0f * cam.aspect;
        float py = (0.5f - v) * 2.0f;

        float rLen = std::sqrt(px * px + py * py + cam.focalLen * cam.focalLen);
        float rx = px / rLen, ry = py / rLen, rz = cam.focalLen / rLen;

        float panScale = std::max(cam.focalLen * 1.75f, 1.0f);
        float yaw = px / panScale;
        float pitch = std::atan2(py, cam.focalLen);
        float cp = std::cos(pitch);
        float pnx = std::sin(yaw) * cp;
        float pny = std::sin(pitch);
        float pnz = std::cos(yaw) * cp;

        float lx = rx + (pnx - rx) * cam.panBlend;
        float ly = ry + (pny - ry) * cam.panBlend;
        float lz = rz + (pnz - rz) * cam.panBlend;

        outRd[0] = cam.right[0] * lx + cam.up[0] * ly + cam.fwd[0] * lz;
        outRd[1] = cam.right[1] * lx + cam.up[1] * ly + cam.fwd[1] * lz;
        outRd[2] = cam.right[2] * lx + cam.up[2] * ly + cam.fwd[2] * lz;
        Norm3Arr(outRd);
    }

    bool IsRayInOpenSky(const float ro[3], const float rd[3]) const {
        if (rd[1] <= 0.020f) return false;
        for (int i = 1; i <= 44; ++i) {
            float t = static_cast<float>(i) * 1.55f;
            float px = ro[0] + rd[0] * t;
            float py = ro[1] + rd[1] * t;
            float pz = ro[2] + rd[2] * t;
            if (py <= ApproxMountainEnvelopeCpu(px, pz)) return false;
        }
        return true;
    }

    bool TryTriggerSkyExcite(float u, float v, float strength) {
        CameraFrame cam = ComputeCameraFrame(m_width, m_height);
        float rd[3]{};
        ComputeRayForUV(cam, u, v, rd);
        if (!IsRayInOpenSky(cam.pos, rd)) return false;

        ExcitePulse& ex = m_excites[m_nextExciteSlot];
        m_nextExciteSlot = (m_nextExciteSlot + 1) % AURORA_MAX_EXCITES;
        ex.az = std::atan2(rd[0], -rd[2]);
        ex.el = std::asin(std::clamp(rd[1], 0.0f, 1.0f));
        ex.age = 0.0f;
        ex.strength = std::clamp(strength, 0.0f, 1.25f);
        return true;
    }

    SceneDescriptor m_desc{};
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
    float m_taskbarOffsetFrac = 0.0f;
    bool m_valleyCacheDirty = true;
    bool m_starCacheDirty = true;

    // Scene visual state
    float m_auroraIntensity = 0.74f;
    float m_auroraSpeed = 0.50f;
    float m_starDensity = 0.70f;
    float m_valleyMist = 0.45f;
    int m_palette = 0;

    double m_simTime = 18.0;
    std::array<ExcitePulse, AURORA_MAX_EXCITES> m_excites{};
    size_t m_nextExciteSlot = 0;

    // Cached static 3D valley G-buffer (3 MRT RGBA16F)
    ComPtr<ID3D11Texture2D> m_valleyBaseTex;
    ComPtr<ID3D11RenderTargetView> m_valleyBaseRtv;
    ComPtr<ID3D11ShaderResourceView> m_valleyBaseSrv;

    ComPtr<ID3D11Texture2D> m_valleyBounceTex;
    ComPtr<ID3D11RenderTargetView> m_valleyBounceRtv;
    ComPtr<ID3D11ShaderResourceView> m_valleyBounceSrv;

    ComPtr<ID3D11Texture2D> m_valleyMetaTex;
    ComPtr<ID3D11RenderTargetView> m_valleyMetaRtv;
    ComPtr<ID3D11ShaderResourceView> m_valleyMetaSrv;

    // Dynamic HDR targets + full-res cached starfield + half-res smooth aurora
    ComPtr<ID3D11Texture2D> m_skyEnvTex;
    ComPtr<ID3D11RenderTargetView> m_skyEnvRtv;
    ComPtr<ID3D11ShaderResourceView> m_skyEnvSrv;

    ComPtr<ID3D11Texture2D> m_starCacheTex;
    ComPtr<ID3D11RenderTargetView> m_starCacheRtv;
    ComPtr<ID3D11ShaderResourceView> m_starCacheSrv;

    ComPtr<ID3D11Texture2D> m_auroraHalfTex;
    ComPtr<ID3D11RenderTargetView> m_auroraHalfRtv;
    ComPtr<ID3D11ShaderResourceView> m_auroraHalfSrv;

    ComPtr<ID3D11Texture2D> m_sceneHdrTex;
    ComPtr<ID3D11RenderTargetView> m_sceneHdrRtv;
    ComPtr<ID3D11ShaderResourceView> m_sceneHdrSrv;

    ComPtr<ID3D11Texture2D> m_bloomTexA;
    ComPtr<ID3D11RenderTargetView> m_bloomRtvA;
    ComPtr<ID3D11ShaderResourceView> m_bloomSrvA;

    ComPtr<ID3D11Texture2D> m_bloomTexB;
    ComPtr<ID3D11RenderTargetView> m_bloomRtvB;
    ComPtr<ID3D11ShaderResourceView> m_bloomSrvB;

    // Shaders & pipeline states
    ComPtr<ID3D11VertexShader> m_vsFullscreen;
    ComPtr<ID3D11PixelShader>  m_psSkyEnv;
    ComPtr<ID3D11PixelShader>  m_psStarCache;
    ComPtr<ID3D11PixelShader>  m_psAuroraHalf;
    ComPtr<ID3D11PixelShader>  m_psValleyBake;
    ComPtr<ID3D11PixelShader>  m_psValleyDyn;
    ComPtr<ID3D11PixelShader>  m_psBrightPass;
    ComPtr<ID3D11PixelShader>  m_psBlur;
    ComPtr<ID3D11PixelShader>  m_psComposite;

    ComPtr<ID3D11Buffer> m_cbFrame;
    ComPtr<ID3D11RasterizerState> m_rsNoCull;
    ComPtr<ID3D11DepthStencilState> m_dssNoDepth;
    ComPtr<ID3D11SamplerState> m_samplerLinear;
};

} // namespace

std::unique_ptr<IWallpaperScene> CreateAuroraValleyScene() {
    return std::make_unique<AuroraValleyScene>();
}

} // namespace suite

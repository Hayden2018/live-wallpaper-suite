// scenes/moonlit_sea/moonlit_sea_scene.cpp
// Ported Moonlit Sea dynamic wallpaper plugin scene for LiveWallpaperSuite:
//   - Shared embedded NASA LRO 2K lunar albedo (IDR_ASSET_MOON_NASA_JPG = 201)
//   - Build-time precompiled /O3 DXBC (.cso) shaders:
//       Pass 1 (cached): Static night sky, 3-layer 3D spherical stars, NASA full moon
//       Pass 2 (per-frame): Star twinkle, drifting silver-lined clouds, 3D raymarched +
//                           22-octave analytical ocean surface with dual-lobe GGX moonglade
//       Pass 3 (per-frame): Highlight bloom, ACES filmic tone map, vignette, IGN dithering
//   - Draggable Moon on bare desktop via HitTestSwallowDrag (with 0.025 center snap detent)
//   - Procedural stereo night-ocean wave DSP (7-pole pink noise + rolling swells + foam)
//     running cleanly on shared suite::WasapiAudioEngine with auto-ducking & 0-CPU idle sleep

#include "core/d3d_utils.h"
#include "core/desktop_host.h"
#include "core/wallpaper_scene.h"
#include "core/wasapi_audio.h"
#include "resource.h"
#include "scenes/moonlit_sea/resources.h"
#include "scenes/scene_registry.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

constexpr double AUDIO_TWO_PI = 6.28318530717958647692;

struct alignas(16) MoonlitFrameParams {
    float resolution[2];
    float time;
    float aspect;
    float horizonY;
    float debugBorder;
    float starAmount;
    float cloudVolume;
    float moonPosX;
    float moonBrightness;
    float pad[2];
};

inline float LerpF(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float ComputeHorizonY(float aspect) {
    float t = Clamp01((aspect - 0.45f) / (1.80f - 0.45f));
    t = t * t * (3.0f - 2.0f * t);
    return 0.37f + 0.04f * t;
}

// =========================================================================
// Procedural Stereo Night-Ocean Wave DSP (ported from wave_audio.cpp)
// =========================================================================
struct FastRng {
    uint64_t state;
    explicit FastRng(uint64_t seed) : state(seed ? seed : 0x9E3779B97F4A7C15ULL) {}
    float NextSigned() {
        uint64_t x = state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        state = x;
        uint32_t r = static_cast<uint32_t>((x * 0x2545F4914F6CDD1DULL) >> 40);
        return (static_cast<float>(r) / 8388608.0f) - 1.0f;
    }
};

struct PinkNoise {
    FastRng rng;
    float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;

    explicit PinkNoise(uint64_t seed) : rng(seed) {}

    float Next() {
        float w = rng.NextSigned();
        b0 = 0.99886f * b0 + w * 0.0555179f;
        b1 = 0.99332f * b1 + w * 0.0750759f;
        b2 = 0.96900f * b2 + w * 0.1538520f;
        b3 = 0.86650f * b3 + w * 0.3104856f;
        b4 = 0.55000f * b4 + w * 0.5329522f;
        b5 = -0.7616f * b5 - w * 0.0168980f;
        float out = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362f) * 0.11f;
        b6 = w * 0.115926f;
        return out;
    }
};

struct TwoPoleLP {
    float z1 = 0.0f;
    float z2 = 0.0f;

    float Process(float x, float cutoffHz, float sampleRate) {
        float c = std::clamp(cutoffHz / sampleRate, 0.0002f, 0.42f);
        float alpha = 1.0f - std::exp(-static_cast<float>(AUDIO_TWO_PI) * c);
        z1 += alpha * (x - z1);
        z2 += alpha * (z1 - z2);
        return z2;
    }
};

struct OceanChannelDSP {
    PinkNoise pink;
    TwoPoleLP deepBedLP;
    TwoPoleLP surfLP1;
    TwoPoleLP surfLP2;
    float foamHP = 0.0f;
    float phaseOffset = 0.0f;

    OceanChannelDSP(uint64_t seed, float stereoOffset)
        : pink(seed), phaseOffset(stereoOffset) {}

    float Sample(double tSec, float sampleRate) {
        float p = pink.Next();

        float deep = deepBedLP.Process(p, 125.0f, sampleRate) * 0.85f;

        double w1Phase = (tSec / 8.2) * AUDIO_TWO_PI + phaseOffset;
        float w1Raw = 0.5f + 0.5f * static_cast<float>(std::sin(w1Phase - 0.32 * std::sin(w1Phase)));
        float w1Env = std::pow(w1Raw, 2.2f);

        double w2Phase = (tSec / 13.7) * AUDIO_TWO_PI + phaseOffset * 1.45 + 1.9;
        float w2Raw = 0.5f + 0.5f * static_cast<float>(std::sin(w2Phase - 0.25 * std::sin(w2Phase)));
        float w2Env = std::pow(w2Raw, 2.6f);

        float breath = 0.72f + 0.28f * static_cast<float>(std::sin((tSec / 29.0) * AUDIO_TWO_PI + 0.7));

        float cutoff1 = 190.0f + w1Env * 1450.0f * breath;
        float cutoff2 = 160.0f + w2Env * 1050.0f;
        float surf1 = surfLP1.Process(p, cutoff1, sampleRate) * (0.20f + 0.95f * w1Env) * breath;
        float surf2 = surfLP2.Process(p, cutoff2, sampleRate) * (0.14f + 0.65f * w2Env);

        foamHP += 0.08f * (p - foamHP);
        float hiss = (p - foamHP) * (w1Env * w1Env * 0.14f + w2Env * w2Env * 0.08f);

        float mixed = deep * 0.62f + surf1 * 0.56f + surf2 * 0.38f + hiss;
        return std::tanh(mixed * 0.92f) * 0.42f;
    }
};

struct OceanStereoSynth {
    OceanChannelDSP dspL{0xA51F39C2D1E74B11ULL, 0.0f};
    OceanChannelDSP dspR{0x4D88C71E59F02A63ULL, 0.42f};
    double sampleTimeSec = 0.0;

    void Fill(float* stereoOut, uint32_t frames, uint32_t sampleRate) {
        if (!stereoOut || frames == 0 || sampleRate == 0) return;
        const double dt = 1.0 / static_cast<double>(sampleRate);
        const float srF = static_cast<float>(sampleRate);
        for (uint32_t i = 0; i < frames; ++i) {
            stereoOut[i * 2 + 0] = dspL.Sample(sampleTimeSec, srF);
            stereoOut[i * 2 + 1] = dspR.Sample(sampleTimeSec, srF);
            sampleTimeSec += dt;
        }
    }
};

std::wstring ToLowerW(std::wstring s) {
    for (wchar_t& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}

class MoonlitSeaScene final : public IWallpaperScene {
public:
    MoonlitSeaScene() {
        m_desc.id = SceneId::MoonlitSea;
        m_desc.key = "moonlit_sea";
        m_desc.shortLabel = L"Moonlit Sea";
        m_desc.displayName = L"Moonlit Sea";
        m_desc.interactionHint = L"Drag the moon directly on your desktop to move it";

        m_desc.controls.push_back(ControlSpec::MakeSlider(
            "StarAmount", L"Stars", 0.65f, false, 0));
        m_desc.controls.push_back(ControlSpec::MakeSlider(
            "CloudVolume", L"Cloud Volume", 0.55f, false, 0));
        m_desc.controls.push_back(ControlSpec::MakeSlider(
            "MoonBrightness", L"Moon Brightness", 0.50f, true, 0));
        m_desc.controls.push_back(ControlSpec::MakeActionButton(
            "CenterMoon", L"Center Moon", 0));

        m_desc.controls.push_back(ControlSpec::MakeToggle(
            "OceanSound", L"Ocean Waves Sound", false,
            L"Playing • auto-mutes on other system audio",
            L"Off (mutes automatically when other audio plays)",
            L"Auto-muted while other system audio plays",
            1, true));
        m_desc.controls.push_back(ControlSpec::MakeSlider(
            "WaveVolume", L"Wave Volume", 0.45f, false, 1, "OceanSound"));

        m_desc.hiddenKeys.push_back(HiddenKeySpec{"MoonPosX", 0.0f});
    }

    ~MoonlitSeaScene() override { Shutdown(); }

    const SceneDescriptor& Descriptor() const override { return m_desc; }

    bool Init(const SceneInitContext& ctx, const SceneParams& initialParams) override {
        Shutdown();

        m_device = ctx.device;
        m_context = ctx.context;
        m_width = std::max<uint32_t>(1, ctx.width);
        m_height = std::max<uint32_t>(1, ctx.height);
        m_renderScale = std::clamp(ctx.renderScale, 0.25f, 1.0f);
        m_shaderDir = ctx.shaderDir;
        m_assetDir = ctx.assetDir;
        m_soundForceOff = ctx.soundForceOff;
        m_skyCacheDirty = true;
        m_simTime = 0.0;
        m_hasSeenParamMoon = false;

        if (!m_device || !m_context) return false;
        if (!CreateSharedStates()) return false;
        if (!LoadMoonTexture()) return false;
        if (!CreateOffscreenTargets()) return false;
        if (!LoadShaders(false)) return false;

        m_synth = std::make_shared<OceanStereoSynth>();
        auto synthRef = m_synth;
        m_audio.Start([synthRef](float* stereo, uint32_t frames, uint32_t sr) {
            synthRef->Fill(stereo, frames, sr);
        });

        ApplyParams(initialParams, false);
        return true;
    }

    bool Resize(uint32_t width, uint32_t height, float /*taskbarBottomFrac*/, float /*taskbarOffsetNdc*/) override {
        if (width == 0 || height == 0) return true;
        if (width == m_width && height == m_height && m_skyCacheTex && m_sceneHdrTex) return true;
        m_width = width;
        m_height = height;
        return CreateOffscreenTargets();
    }

    bool ReloadShaders() override {
        return LoadShaders(true);
    }

    void ApplyParams(const SceneParams& params, bool audioSystemPaused) override {
        float newStars = Clamp01(params.Get("StarAmount", 0.65f));
        float newClouds = Clamp01(params.Get("CloudVolume", 0.55f));
        float newBright = Clamp01(params.Get("MoonBrightness", 0.50f));
        float paramMoonX = std::clamp(params.Get("MoonPosX", 0.0f), -1.0f, 1.0f);

        bool skyChanged = (std::fabs(newStars - m_starAmount) > 1e-4f) ||
                          (std::fabs(newBright - m_moonBrightness) > 1e-4f);

        if (!m_hasSeenParamMoon || std::fabs(paramMoonX - m_lastParamMoonPosX) > 1e-4f) {
            if (std::fabs(paramMoonX - m_moonPosX) > 1e-4f) {
                skyChanged = true;
            }
            m_moonPosX = paramMoonX;
            m_moonPosXAtomic.store(m_moonPosX, std::memory_order_relaxed);
            m_lastParamMoonPosX = paramMoonX;
            m_hasSeenParamMoon = true;
        }

        m_starAmount = newStars;
        m_cloudVolume = newClouds;
        m_moonBrightness = newBright;
        if (skyChanged) m_skyCacheDirty = true;

        bool audioOn = !m_soundForceOff && params.GetBool("OceanSound", false);
        float audioVol = Clamp01(params.Get("WaveVolume", 0.45f));
        m_audio.SetEnabled(audioOn);
        m_audio.SetVolume(audioVol);
        m_audio.SetSystemPaused(audioSystemPaused);
    }

    void OnReset(SceneParams& params) override {
        params.Set("MoonPosX", 0.0f);
        m_moonPosX = 0.0f;
        m_lastParamMoonPosX = 0.0f;
        m_hasSeenParamMoon = true;
        m_moonPosXAtomic.store(0.0f, std::memory_order_relaxed);
        m_skyCacheDirty = true;
    }

    void OnAction(const std::string& actionKey, SceneParams& params, bool& outParamsDirty) override {
        if (actionKey == "CenterMoon") {
            m_moonPosX = 0.0f;
            m_lastParamMoonPosX = 0.0f;
            m_hasSeenParamMoon = true;
            m_moonPosXAtomic.store(0.0f, std::memory_order_relaxed);
            m_skyCacheDirty = true;
            params.Set("MoonPosX", 0.0f);
            outParamsDirty = true;
        }
    }

    void SetAudioSystemPaused(bool paused) override {
        m_audio.SetSystemPaused(paused);
    }

    bool IsAudioAutoMuted() const override {
        return m_audio.IsAutoMuted();
    }

    void StepSimulation(float dtSec) override {
        m_simTime += static_cast<double>(dtSec);
    }

    void UpdateAndRender(ID3D11RenderTargetView* backBufferRtv,
                         uint32_t outW, uint32_t outH,
                         float dtSec, float elapsedSec) override {
        if (!m_context || !backBufferRtv || !m_vs || !m_psOcean || !m_psComposite) return;

        StepSimulation(dtSec);
        float tSec = (elapsedSec > 0.0f) ? elapsedSec : static_cast<float>(m_simTime);

        if (m_skyCacheDirty) {
            RebuildSkyCache(outW, outH);
        }

        ID3D11Buffer* cb = m_cbParams.Get();
        ID3D11SamplerState* samp = m_samplerLinear.Get();
        ID3D11ShaderResourceView* nullSrv = nullptr;

        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->RSSetState(m_rsNoCull.Get());
        m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
        m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        m_context->VSSetShader(m_vs.Get(), nullptr, 0);
        m_context->PSSetConstantBuffers(0, 1, &cb);
        m_context->PSSetSamplers(0, 1, &samp);

        // Pass 2: Animated clouds + 3D ocean -> m_sceneHdrRtv (RGBA16F)
        {
            UploadFrameParams(m_sceneWidth, m_sceneHeight, outW, outH, tSec);
            D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(m_sceneWidth), static_cast<float>(m_sceneHeight), 0.0f, 1.0f};
            ID3D11RenderTargetView* rtv = m_sceneHdrRtv.Get();
            ID3D11ShaderResourceView* skySrv = m_skyCacheSrv.Get();

            m_context->OMSetRenderTargets(1, &rtv, nullptr);
            m_context->RSSetViewports(1, &vp);
            m_context->PSSetShader(m_psOcean.Get(), nullptr, 0);
            m_context->PSSetShaderResources(0, 1, &skySrv);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 1, &nullSrv);
        }

        // Pass 3: Highlight bloom + ACES filmic + vignette + IGN dithering -> backBufferRtv
        {
            UploadFrameParams(outW, outH, outW, outH, tSec);
            D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(outW), static_cast<float>(outH), 0.0f, 1.0f};
            ID3D11RenderTargetView* rtv = backBufferRtv;
            ID3D11ShaderResourceView* hdrSrv = m_sceneHdrSrv.Get();

            m_context->OMSetRenderTargets(1, &rtv, nullptr);
            m_context->RSSetViewports(1, &vp);
            m_context->PSSetShader(m_psComposite.Get(), nullptr, 0);
            m_context->PSSetShaderResources(0, 1, &hdrSrv);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 1, &nullSrv);
        }
    }

    // Thread-safe fast hit-test matching sky_cache.hlsl exact screen-space Moon disc geometry
    bool HitTestSwallowDrag(float u, float v, int screenW, int screenH) const override {
        if (screenW <= 0 || screenH <= 0) return false;
        const float aspect = static_cast<float>(screenW) / static_cast<float>(screenH);
        const float focal = LerpF(0.92f, 1.68f, Smoothstep(0.42f, 1.50f, aspect));
        const float moonAngRad = 0.044f * LerpF(0.66f, 1.0f, Smoothstep(0.42f, 1.45f, aspect))
                                 * (1.68f / std::max(focal, 0.9f)) * 0.88f;
        const float discRadUV = std::tan(moonAngRad) * focal;
        const float grabRadPx = discRadUV * static_cast<float>(screenH) * 1.15f;

        const float curMoonX = m_moonPosXAtomic.load(std::memory_order_relaxed);
        const float screenU = 0.5f + std::clamp(curMoonX, -1.0f, 1.0f) * 0.30f;
        const float screenV = LerpF(0.69f, 0.74f, Smoothstep(0.42f, 1.50f, aspect));

        const float dx = (u - screenU) * static_cast<float>(screenW);
        const float dy = (v - (1.0f - screenV)) * static_cast<float>(screenH);
        return (dx * dx + dy * dy) <= (grabRadPx * grabRadPx);
    }

    void OnDesktopInput(const DesktopInputEvent& ev, SceneParams& params, bool& outParamsDirty) override {
        if (ev.type == DesktopInputType::DragStart) {
            m_draggingMoon = true;
            m_dragStartU = ev.u;
            m_dragStartMoonX = m_moonPosX;
        } else if (ev.type == DesktopInputType::DragMove && m_draggingMoon) {
            float du = ev.u - m_dragStartU;
            float nextPos = std::clamp(m_dragStartMoonX + du / 0.30f, -1.0f, 1.0f);
            // Subtle center snap detent matching standalone Moonlit Sea
            if (std::fabs(nextPos) < 0.025f) nextPos = 0.0f;
            if (std::fabs(nextPos - m_moonPosX) > 1e-4f) {
                m_moonPosX = nextPos;
                m_lastParamMoonPosX = nextPos;
                m_hasSeenParamMoon = true;
                m_moonPosXAtomic.store(nextPos, std::memory_order_relaxed);
                m_skyCacheDirty = true;
                params.Set("MoonPosX", nextPos);
                // Do NOT set outParamsDirty here — saving INI synchronously on DragMove
                // causes disk I/O stalls at 125-1000 Hz! Persist strictly on DragEnd.
            }
        } else if (ev.type == DesktopInputType::DragEnd && m_draggingMoon) {
            if (ev.screenW > 0) {
                float du = ev.u - m_dragStartU;
                float nextPos = std::clamp(m_dragStartMoonX + du / 0.30f, -1.0f, 1.0f);
                if (std::fabs(nextPos) < 0.025f) nextPos = 0.0f;
                if (std::fabs(nextPos - m_moonPosX) > 1e-4f) {
                    m_moonPosX = nextPos;
                    m_lastParamMoonPosX = nextPos;
                    m_hasSeenParamMoon = true;
                    m_moonPosXAtomic.store(nextPos, std::memory_order_relaxed);
                    m_skyCacheDirty = true;
                }
            }
            m_draggingMoon = false;
            params.Set("MoonPosX", m_moonPosX);
            outParamsDirty = true;
        }
    }

    void HandlePreviewArgs(const std::vector<std::wstring>& args, SceneParams& params) override {
        for (const auto& raw : args) {
            std::wstring lower = ToLowerW(raw);
            if (lower.rfind(L"--moon-x=", 0) == 0) {
                params.Set("MoonPosX", std::clamp(static_cast<float>(_wtof(lower.c_str() + 9)), -1.0f, 1.0f));
            } else if (lower.rfind(L"--clouds=", 0) == 0) {
                params.Set("CloudVolume", Clamp01(static_cast<float>(_wtof(lower.c_str() + 9))));
            } else if (lower.rfind(L"--stars=", 0) == 0) {
                params.Set("StarAmount", Clamp01(static_cast<float>(_wtof(lower.c_str() + 8))));
            } else if (lower.rfind(L"--brightness=", 0) == 0) {
                params.Set("MoonBrightness", Clamp01(static_cast<float>(_wtof(lower.c_str() + 13))));
            }
        }
    }

    void Shutdown() override {
        m_audio.Shutdown();
        m_synth.reset();
        if (m_context) {
            ID3D11ShaderResourceView* nullSrv = nullptr;
            m_context->PSSetShaderResources(0, 1, &nullSrv);
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
        }
        m_samplerLinear.Reset();
        m_dssNoDepth.Reset();
        m_rsNoCull.Reset();
        m_cbParams.Reset();
        m_psComposite.Reset();
        m_psOcean.Reset();
        m_psSkyCache.Reset();
        m_vs.Reset();
        m_sceneHdrSrv.Reset(); m_sceneHdrRtv.Reset(); m_sceneHdrTex.Reset();
        m_skyCacheSrv.Reset(); m_skyCacheRtv.Reset(); m_skyCacheTex.Reset();
        m_moonSrv.Reset();     m_moonTex.Reset();
        m_context = nullptr;
        m_device = nullptr;
    }

private:
    bool CreateSharedStates() {
        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.ByteWidth = sizeof(MoonlitFrameParams);
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_cbParams))) return false;

        D3D11_RASTERIZER_DESC rsDesc{};
        rsDesc.FillMode = D3D11_FILL_SOLID;
        rsDesc.CullMode = D3D11_CULL_NONE;
        rsDesc.DepthClipEnable = FALSE;
        if (FAILED(m_device->CreateRasterizerState(&rsDesc, &m_rsNoCull))) return false;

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

    bool LoadMoonTexture() {
        m_moonSrv.Reset();
        m_moonTex.Reset();

        std::wstring moonPath = m_assetDir.empty() ? L"" : (m_assetDir + L"\\moon_nasa.jpg");
        uint32_t w = 0, h = 0;
        std::vector<uint8_t> rgba;
        if (!LoadImageRgba8FromResourceOrFile(moonPath, IDR_ASSET_MOON_NASA_JPG, w, h, rgba)) {
            Logger::Info(L"WARN: MoonlitSeaScene failed to load NASA moon texture; using fallback.");
            w = 4; h = 4;
            rgba.assign(w * h * 4, 210);
        }
        return CreateMipmappedTextureRGBA8(m_device, m_context, w, h, rgba.data(), m_moonTex, m_moonSrv);
    }

    bool CreateOffscreenTargets() {
        m_skyCacheSrv.Reset(); m_skyCacheRtv.Reset(); m_skyCacheTex.Reset();
        m_sceneHdrSrv.Reset(); m_sceneHdrRtv.Reset(); m_sceneHdrTex.Reset();

        m_sceneWidth  = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_width * m_renderScale)));
        m_sceneHeight = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_height * m_renderScale)));

        if (!CreateHdrTarget(m_device, m_width, m_height, m_skyCacheTex, m_skyCacheRtv, m_skyCacheSrv)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_sceneHdrTex, m_sceneHdrRtv, m_sceneHdrSrv)) return false;
        m_skyCacheDirty = true;
        return true;
    }

    bool LoadShaders(bool forceLiveDiskCompile) {
        const std::wstring skyPath   = m_shaderDir + L"\\sky_cache.hlsl";
        const std::wstring oceanPath = m_shaderDir + L"\\moonlit_sea.hlsl";
        const std::wstring compPath  = m_shaderDir + L"\\composite.hlsl";

        ComPtr<ID3D11VertexShader> newVs;
        ComPtr<ID3D11PixelShader> newPsSky, newPsOcean, newPsComp;

        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_MOONLIT_CSO_VS_QUAD,      skyPath,   IDR_MOONLIT_HLSL_SKY_CACHE, IDR_MOONLIT_HLSL_COMMON, "sky_cache.hlsl",   "VSMain", newVs))      return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_MOONLIT_CSO_PS_SKY_CACHE, skyPath,   IDR_MOONLIT_HLSL_SKY_CACHE, IDR_MOONLIT_HLSL_COMMON, "sky_cache.hlsl",   "PSMain", newPsSky))   return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_MOONLIT_CSO_PS_OCEAN,     oceanPath, IDR_MOONLIT_HLSL_OCEAN,     IDR_MOONLIT_HLSL_COMMON, "moonlit_sea.hlsl", "PSMain", newPsOcean)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveDiskCompile, IDR_MOONLIT_CSO_PS_COMPOSITE, compPath,  IDR_MOONLIT_HLSL_COMPOSITE, IDR_MOONLIT_HLSL_COMMON, "composite.hlsl",   "PSMain", newPsComp))  return false;

        m_vs         = std::move(newVs);
        m_psSkyCache = std::move(newPsSky);
        m_psOcean    = std::move(newPsOcean);
        m_psComposite = std::move(newPsComp);
        m_skyCacheDirty = true;
        return true;
    }

    void UploadFrameParams(uint32_t targetW, uint32_t targetH, uint32_t outW, uint32_t outH, float timeSec) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_context->Map(m_cbParams.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* p = static_cast<MoonlitFrameParams*>(mapped.pData);
            float aspect = static_cast<float>(std::max<uint32_t>(1, outW)) / static_cast<float>(std::max<uint32_t>(1, outH));
            p->resolution[0] = static_cast<float>(targetW);
            p->resolution[1] = static_cast<float>(targetH);
            p->time = timeSec;
            p->aspect = aspect;
            p->horizonY = ComputeHorizonY(aspect);
            p->debugBorder = 0.0f;
            p->starAmount = m_starAmount;
            p->cloudVolume = m_cloudVolume;
            p->moonPosX = m_moonPosX;
            p->moonBrightness = (m_moonBrightness <= 0.5f)
                ? (0.35f + (m_moonBrightness / 0.5f) * 0.65f)
                : (1.0f + ((m_moonBrightness - 0.5f) / 0.5f) * 0.85f);
            p->pad[0] = p->pad[1] = 0.0f;
            m_context->Unmap(m_cbParams.Get(), 0);
        }
    }

    void RebuildSkyCache(uint32_t outW, uint32_t outH) {
        if (!m_skyCacheDirty || !m_skyCacheRtv || !m_psSkyCache) return;

        UploadFrameParams(m_width, m_height, outW, outH, 0.0f);

        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f};
        ID3D11ShaderResourceView* nullSrv = nullptr;
        ID3D11ShaderResourceView* moonSrv = m_moonSrv.Get();
        ID3D11SamplerState* samp = m_samplerLinear.Get();
        ID3D11RenderTargetView* rtv = m_skyCacheRtv.Get();
        ID3D11Buffer* cb = m_cbParams.Get();

        m_context->PSSetShaderResources(0, 1, &nullSrv);
        m_context->OMSetRenderTargets(1, &rtv, nullptr);
        m_context->RSSetState(m_rsNoCull.Get());
        m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
        m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        m_context->RSSetViewports(1, &vp);
        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->VSSetShader(m_vs.Get(), nullptr, 0);
        m_context->PSSetShader(m_psSkyCache.Get(), nullptr, 0);
        m_context->PSSetConstantBuffers(0, 1, &cb);
        m_context->PSSetSamplers(0, 1, &samp);
        m_context->PSSetShaderResources(0, 1, &moonSrv);

        m_context->Draw(3, 0);
        m_context->PSSetShaderResources(0, 1, &nullSrv);
        m_skyCacheDirty = false;
    }

    SceneDescriptor m_desc{};
    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    std::wstring m_shaderDir;
    std::wstring m_assetDir;

    uint32_t m_width = 1;
    uint32_t m_height = 1;
    uint32_t m_sceneWidth = 1;
    uint32_t m_sceneHeight = 1;
    float m_renderScale = 1.0f;
    bool m_soundForceOff = false;
    bool m_skyCacheDirty = true;
    double m_simTime = 0.0;

    // Visual & interaction state
    float m_starAmount = 0.65f;
    float m_cloudVolume = 0.55f;
    float m_moonBrightness = 0.50f;
    float m_moonPosX = 0.0f;
    float m_lastParamMoonPosX = 0.0f;
    bool  m_hasSeenParamMoon = false;
    std::atomic<float> m_moonPosXAtomic{0.0f};

    bool  m_draggingMoon = false;
    float m_dragStartU = 0.5f;
    float m_dragStartMoonX = 0.0f;

    // Procedural stereo ocean audio on shared WasapiAudioEngine
    std::shared_ptr<OceanStereoSynth> m_synth;
    WasapiAudioEngine m_audio;

    // GPU resources
    ComPtr<ID3D11Texture2D> m_moonTex;
    ComPtr<ID3D11ShaderResourceView> m_moonSrv;

    ComPtr<ID3D11Texture2D> m_skyCacheTex;
    ComPtr<ID3D11RenderTargetView> m_skyCacheRtv;
    ComPtr<ID3D11ShaderResourceView> m_skyCacheSrv;

    ComPtr<ID3D11Texture2D> m_sceneHdrTex;
    ComPtr<ID3D11RenderTargetView> m_sceneHdrRtv;
    ComPtr<ID3D11ShaderResourceView> m_sceneHdrSrv;

    ComPtr<ID3D11VertexShader> m_vs;
    ComPtr<ID3D11PixelShader>  m_psSkyCache;
    ComPtr<ID3D11PixelShader>  m_psOcean;
    ComPtr<ID3D11PixelShader>  m_psComposite;

    ComPtr<ID3D11Buffer> m_cbParams;
    ComPtr<ID3D11RasterizerState> m_rsNoCull;
    ComPtr<ID3D11DepthStencilState> m_dssNoDepth;
    ComPtr<ID3D11SamplerState> m_samplerLinear;
};

} // namespace

std::unique_ptr<IWallpaperScene> CreateMoonlitSeaScene() {
    return std::make_unique<MoonlitSeaScene>();
}

} // namespace suite

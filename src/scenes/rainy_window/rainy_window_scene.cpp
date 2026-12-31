// scenes/rainy_window/rainy_window_scene.cpp
// Ported Rainy Night Windowpane (v4) plugin scene for LiveWallpaperSuite:
//   - 5-pass HDR bokeh cityscape (city_scene -> 48-tap Vogel bokeh -> 2-pass mist
//     -> 16-strip-binned plano-convex refracting raindrops -> HDR bloom + ACES + IGN)
//   - 3 Moods: Tokyo Neon, Warm Amber, Midnight Blue
//   - Rain Intensity, Glass Mist, City Glow, Bokeh Size sliders
//   - Click bare desktop to add a cluster of glistening raindrops
//   - Procedural stereo rain-on-glass ambient synth via core::WasapiAudioEngine
//   - Build-time FXC /O3 precompiled .cso shaders with live disk Reload Shaders

#include "core/d3d_utils.h"
#include "core/desktop_host.h"
#include "core/wallpaper_scene.h"
#include "core/wasapi_audio.h"
#include "scenes/rainy_window/resources.h"
#include "scenes/scene_registry.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

constexpr int MAX_HERO_DROPS  = 88;
constexpr int MAX_TRAIL_BEADS = 180;
constexpr int NUM_STRIPS      = 16;

struct alignas(16) FrameParams {
    float   resolution[2];
    float   outputRes[2];
    float   time;
    float   aspect;
    float   horizonY;
    int32_t mood;

    float   rainIntensity;
    float   glassMist;
    float   cityGlow;
    int32_t dropCount;

    int32_t trailCount;
    float   blurRadius;
    float   debugBorder;
    float   bokehSize;

    uint32_t stripRanges[16][4];
};

struct GpuHeroDrop {
    float posX;
    float posY;
    float radius;
    float stretch;
    float velX;
    float velY;
    float mass;
    float seed;
};

struct GpuTrailBead {
    float posX;
    float posY;
    float radius;
    float alpha;
};

struct SimDrop {
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float radius = 0.012f;
    float mass = 1.0f;
    float pinThreshold = 1.1f;
    float wobblePhase = 0.0f;
    float wobbleFreq = 18.0f;
    float seed = 0.0f;
    float trailDist = 0.0f;
    float nextShedDist = 0.022f;
    bool  sliding = false;
    bool  alive = false;
};

struct SimTrail {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 0.004f;
    float life = 1.0f;
    float maxLife = 6.0f;
};

float ComputeHorizonY(float aspect, float taskbarShift) {
    float portraitLift = (1.0f - Smoothstep(0.55f, 1.35f, aspect)) * 0.055f;
    float ultraLift    = Smoothstep(2.10f, 3.55f, aspect) * 0.032f;
    return std::clamp(0.335f + portraitLift + ultraLift + taskbarShift, 0.28f, 0.50f);
}

// =========================================================================
// Procedural Stereo Rain-on-Glass Ambient Synth (runs inside WasapiAudioEngine)
// =========================================================================
struct RainFastRng {
    uint64_t state;
    explicit RainFastRng(uint64_t seed) : state(seed ? seed : 0x9E3779B97F4A7C15ULL) {}

    uint32_t NextU32() {
        uint64_t x = state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        state = x;
        return static_cast<uint32_t>((x * 0x2545F4914F6CDD1DULL) >> 32);
    }

    float Next01() {
        return static_cast<float>(NextU32() >> 8) * (1.0f / 16777216.0f);
    }

    float NextSigned() {
        return Next01() * 2.0f - 1.0f;
    }
};

struct RainPinkNoise {
    RainFastRng rng;
    float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;

    explicit RainPinkNoise(uint64_t seed) : rng(seed) {}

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

struct RainTwoPoleLP {
    float z1 = 0.0f;
    float z2 = 0.0f;

    float Process(float x, float cutoffHz, float sampleRate) {
        float c = std::clamp(cutoffHz / sampleRate, 0.0002f, 0.42f);
        float alpha = 1.0f - std::exp(-kTwoPi * c);
        z1 += alpha * (x - z1);
        z2 += alpha * (z1 - z2);
        return z2;
    }
};

struct GlassTapVoice {
    bool active = false;
    float phase = 0.0f;
    float freqHz = 2200.0f;
    float amp = 0.0f;
    float decayPerSample = 0.995f;
    float panL = 0.7f;
    float panR = 0.7f;
};

struct StereoRainSynth {
    std::atomic<float> rainIntensity{0.65f};

    RainPinkNoise pinkL{0x61B29F4C3D18E705ULL};
    RainPinkNoise pinkR{0xB39E4D278C51A42FULL};
    RainFastRng   dropRng{0x77A1C034E298B51DULL};

    RainTwoPoleLP rumbleL, rumbleR;
    RainTwoPoleLP bedL, bedR;
    RainTwoPoleLP hissLP_L, hissLP_R;

    static constexpr int MAX_TAPS = 16;
    std::array<GlassTapVoice, MAX_TAPS> taps{};
    int nextTapSlot = 0;
    double sampleTimeSec = 0.0;

    void Fill(float* stereoOut, uint32_t frames, uint32_t sampleRate) {
        const float srF = static_cast<float>(std::max<uint32_t>(8000, sampleRate));
        const double dt = 1.0 / static_cast<double>(srF);
        const float rAmt = Clamp01(rainIntensity.load(std::memory_order_relaxed));
        const float bedLevel = 0.24f + 0.76f * rAmt;
        const float invSrTwoPi = kTwoPi / srF;

        for (uint32_t f = 0; f < frames; ++f) {
            float sq1 = 0.5f + 0.5f * static_cast<float>(std::sin((sampleTimeSec / 11.4) * 6.283185307179586));
            float sq2 = 0.5f + 0.5f * static_cast<float>(std::sin((sampleTimeSec / 19.7) * 6.283185307179586 + 1.8));
            float squall = 0.76f + 0.16f * sq1 + 0.08f * sq2;

            float pL = pinkL.Next();
            float pR = pinkR.Next();

            float lowL = rumbleL.Process(pL, 115.0f, srF) * 0.62f;
            float lowR = rumbleR.Process(pR, 115.0f, srF) * 0.62f;

            float cutoff = (520.0f + 680.0f * rAmt) * squall;
            float midL = bedL.Process(pL, cutoff, srF) * 0.72f * bedLevel * squall;
            float midR = bedR.Process(pR, cutoff * 0.96f, srF) * 0.72f * bedLevel * squall;

            float sL = hissLP_L.Process(pL, 3400.0f, srF) - midL * 0.55f;
            float sR = hissLP_R.Process(pR, 3400.0f, srF) - midR * 0.55f;
            float shimmerGain = (0.04f + 0.13f * rAmt) * squall;

            float tapsPerSec = 2.5f + 26.0f * rAmt * squall;
            if (dropRng.Next01() < tapsPerSec / srF) {
                auto& v = taps[nextTapSlot];
                nextTapSlot = (nextTapSlot + 1) % MAX_TAPS;
                v.active = true;
                v.phase = 0.0f;
                float sizeRnd = dropRng.Next01();
                v.freqHz = 850.0f + sizeRnd * sizeRnd * 2650.0f;
                float decayMs = 7.0f + (1.0f - sizeRnd) * 16.0f;
                v.decayPerSample = std::exp(-1.0f / std::max(1.0f, (decayMs * 0.001f) * srF));
                v.amp = (0.045f + 0.115f * (1.0f - sizeRnd * 0.6f)) * (0.45f + 0.55f * rAmt);
                float pan = dropRng.Next01();
                v.panL = std::cos(pan * 1.5707963f);
                v.panR = std::sin(pan * 1.5707963f);
            }

            float tapSumL = 0.0f, tapSumR = 0.0f;
            for (auto& v : taps) {
                if (!v.active) continue;
                float s = std::sin(v.phase) * v.amp;
                v.phase += v.freqHz * invSrTwoPi;
                v.freqHz *= 0.9996f;
                v.amp *= v.decayPerSample;
                if (v.amp < 1e-4f) v.active = false;
                tapSumL += s * v.panL;
                tapSumR += s * v.panR;
            }

            float mixL = lowL + midL + sL * shimmerGain + tapSumL;
            float mixR = lowR + midR + sR * shimmerGain + tapSumR;

            // Match standalone RainAudioEngine cozy gain (WasapiAudioEngine applies vol*vol)
            stereoOut[f * 2 + 0] = std::tanh(mixL * 0.90f) * 0.44f;
            stereoOut[f * 2 + 1] = std::tanh(mixR * 0.90f) * 0.44f;
            sampleTimeSec += dt;
        }
    }
};

// =========================================================================
// RainyWindowScene Plugin Implementation
// =========================================================================
class RainyWindowScene final : public IWallpaperScene {
public:
    RainyWindowScene() { BuildDescriptor(); }
    ~RainyWindowScene() override { Shutdown(); }

    const SceneDescriptor& Descriptor() const override { return m_desc; }

    bool Init(const SceneInitContext& ctx, const SceneParams& initialParams) override {
        Shutdown();
        auto t0 = std::chrono::steady_clock::now();

        m_device = ctx.device;
        m_context = ctx.context;
        m_width = std::max<uint32_t>(1, ctx.width);
        m_height = std::max<uint32_t>(1, ctx.height);
        m_renderScale = std::clamp(ctx.renderScale, 0.25f, 1.0f);
        m_taskbarShift = std::clamp(ctx.taskbarOffsetNdc, -0.16f, 0.16f) * 0.70f;
        m_shaderDir = ctx.shaderDir;
        m_soundForceOff = ctx.soundForceOff;
        m_rngState = 0x5A17C93Du;
        m_simTime = 0.0f;

        ReadParams(initialParams);

        if (!CreateStatesAndBuffers()) return false;
        if (!CreateOffscreenTargets()) return false;
        if (!LoadShaders(false)) return false;

        InitSimulation();
        // Brief initial warm-up so droplets & wet trails look naturally alive on frame 1
        for (int i = 0; i < 120; ++i) {
            m_simTime = static_cast<float>(i) / 60.0f;
            UpdateSimulation(1.0f / 60.0f, m_simTime);
        }

        m_audio.Start([this](float* buf, uint32_t frames, uint32_t sr) {
            m_synth.Fill(buf, frames, sr);
        });
        ApplyParams(initialParams, false);

        auto t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        wchar_t logBuf[160]{};
        swprintf_s(logBuf, L"RainyWindowScene::Init total=%.1fms (%ux%u)", ms, m_width, m_height);
        Logger::Info(logBuf);
        return true;
    }

    bool Resize(uint32_t width, uint32_t height, float /*taskbarBottomFrac*/, float taskbarOffsetNdc) override {
        m_taskbarShift = std::clamp(taskbarOffsetNdc, -0.16f, 0.16f) * 0.70f;
        if (width == 0 || height == 0) return true;
        bool sizeChanged = (width != m_width || height != m_height);
        m_width = width;
        m_height = height;
        if (!sizeChanged) return true;
        if (!CreateOffscreenTargets()) return false;
        InitSimulation();
        return true;
    }

    bool ReloadShaders() override {
        return LoadShaders(true);
    }

    void ApplyParams(const SceneParams& params, bool audioSystemPaused) override {
        ReadParams(params);
        m_synth.rainIntensity.store(m_rainIntensity, std::memory_order_relaxed);
        m_audio.SetVolume(m_soundVolume);
        m_audio.SetSystemPaused(audioSystemPaused);
        m_audio.SetEnabled(!m_soundForceOff && m_soundEnabled);
    }

    void OnReset(SceneParams& params) override {
        params = MakeDefaultParams(m_desc);
        ReadParams(params);
        InitSimulation();
    }

    void SetAudioSystemPaused(bool paused) override {
        m_audio.SetSystemPaused(paused);
    }

    bool IsAudioAutoMuted() const override {
        return m_audio.IsAutoMuted();
    }

    void OnDesktopInput(const DesktopInputEvent& ev, SceneParams& /*params*/, bool& /*outParamsDirty*/) override {
        if (ev.type == DesktopInputType::Click) {
            OnGlassClick(ev.u, ev.v);
        }
    }

    void HandlePreviewArgs(const std::vector<std::wstring>& args, SceneParams& params) override {
        for (const auto& raw : args) {
            std::wstring a = raw;
            std::transform(a.begin(), a.end(), a.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (a.rfind(L"--mood=", 0) == 0) {
                std::wstring v = a.substr(7);
                if (v == L"tokyo" || v == L"neon")         params.Set("Mood", 0.0f);
                else if (v == L"amber" || v == L"warm")    params.Set("Mood", 1.0f);
                else if (v == L"midnight" || v == L"blue") params.Set("Mood", 2.0f);
            } else if (a.rfind(L"--rain=", 0) == 0) {
                params.Set("RainIntensity", Clamp01(static_cast<float>(_wtof(a.substr(7).c_str()))));
            } else if (a.rfind(L"--mist=", 0) == 0) {
                params.Set("GlassMist", Clamp01(static_cast<float>(_wtof(a.substr(7).c_str()))));
            } else if (a.rfind(L"--glow=", 0) == 0) {
                params.Set("CityGlow", Clamp01(static_cast<float>(_wtof(a.substr(7).c_str()))));
            } else if (a.rfind(L"--bokeh=", 0) == 0) {
                params.Set("BokehSize", Clamp01(static_cast<float>(_wtof(a.substr(8).c_str()))));
            }
        }
    }

    void StepSimulation(float dtSec) override {
        float dt = std::clamp(dtSec, 0.001f, 0.05f);
        m_simTime += dt;
        UpdateSimulation(dt, m_simTime);
    }

    void UpdateAndRender(ID3D11RenderTargetView* backBufferRtv,
                         uint32_t outW, uint32_t outH,
                         float dtSec, float /*elapsedSec*/) override {
        if (!m_context || !backBufferRtv || !m_vs || !m_psGlass || !m_psComposite) return;
        StepSimulation(dtSec);
        UploadDynamicGpuData();
        ExecuteRenderPasses(backBufferRtv, outW, outH, m_simTime);
    }

    void Shutdown() override {
        m_audio.Shutdown();
        m_samplerLinear.Reset();
        m_rsNoCull.Reset();
        m_cbParams.Reset();
        m_psComposite.Reset();
        m_psGlass.Reset();
        m_psMist.Reset();
        m_psBokeh.Reset();
        m_psCity.Reset();
        m_vs.Reset();
        m_trailSrv.Reset(); m_trailBuf.Reset();
        m_dropSrv.Reset();  m_dropBuf.Reset();
        m_sceneHdrSrv.Reset(); m_sceneHdrRtv.Reset(); m_sceneHdrTex.Reset();
        m_cityMistBSrv.Reset(); m_cityMistBRtv.Reset(); m_cityMistBTex.Reset();
        m_cityMistASrv.Reset(); m_cityMistARtv.Reset(); m_cityMistATex.Reset();
        m_cityBokehSrv.Reset(); m_cityBokehRtv.Reset(); m_cityBokehTex.Reset();
        m_citySharpSrv.Reset(); m_citySharpRtv.Reset(); m_citySharpTex.Reset();
        m_device = nullptr;
        m_context = nullptr;
    }

private:
    void BuildDescriptor() {
        m_desc.id = SceneId::RainyWindow;
        m_desc.key = "rainy_window";
        m_desc.shortLabel = L"Rainy Window";
        m_desc.displayName = L"Rainy Window";
        m_desc.interactionHint = L"Click desktop to add raindrops";

        auto fmtPctOrWord = [](const wchar_t* zeroWord) {
            return [zeroWord](float v, const SceneParams&) -> std::wstring {
                if (v < 0.02f) return zeroWord;
                wchar_t b[16]{};
                swprintf_s(b, L"%d%%", static_cast<int>(std::lround(v * 100.0f)));
                return b;
            };
        };

        m_desc.controls = {
            ControlSpec::MakePillGroup("Mood", L"", 0, {
                {L"Tokyo Neon",    true, 0.98f, 0.36f, 0.62f},
                {L"Warm Amber",    true, 1.00f, 0.72f, 0.28f},
                {L"Midnight Blue", true, 0.36f, 0.68f, 1.00f},
            }, 0),
            ControlSpec::MakeSlider("RainIntensity", L"Rain Intensity", 0.65f, false, 0, "", fmtPctOrWord(L"Mist")),
            ControlSpec::MakeSlider("GlassMist",     L"Glass Mist",     0.52f, false, 0, "", fmtPctOrWord(L"Clear")),
            ControlSpec::MakeSlider("CityGlow",      L"City Glow",      0.56f, false, 0),
            ControlSpec::MakeSlider("BokehSize",     L"Bokeh Size",     0.55f, false, 0, "", fmtPctOrWord(L"Crisp")),
            ControlSpec::MakeToggle("RainSound", L"Rain on Glass Sound", false,
                L"On • procedural ambient rain (auto-ducks)",
                L"Off • silent visual rainfall",
                L"Auto-muted while other apps play audio",
                1, true),
            ControlSpec::MakeSlider("SoundVolume", L"Rain Volume", 0.48f, false, 1, "RainSound"),
        };
    }

    void ReadParams(const SceneParams& p) {
        m_mood          = std::clamp(p.GetInt("Mood", 0), 0, 2);
        m_rainIntensity = Clamp01(p.Get("RainIntensity", 0.65f));
        m_glassMist     = Clamp01(p.Get("GlassMist", 0.52f));
        m_cityGlow      = Clamp01(p.Get("CityGlow", 0.56f));
        m_bokehSize     = Clamp01(p.Get("BokehSize", 0.55f));
        m_soundEnabled  = p.GetBool("RainSound", false);
        m_soundVolume   = Clamp01(p.Get("SoundVolume", 0.48f));
    }

    float Rand01() {
        m_rngState += 0x6D2B79F5u;
        uint32_t t = (m_rngState ^ (m_rngState >> 15)) * (1u | m_rngState);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return static_cast<float>(t ^ (t >> 14)) / 4294967296.0f;
    }

    float GetGlassHeightUnits() const {
        float aspect = static_cast<float>(m_width) / static_cast<float>(std::max<uint32_t>(1, m_height));
        return 1.52f + (1.0f - 1.52f) * Smoothstep(0.50f, 1.35f, aspect);
    }

    void ScreenToGlass(float normU, float normV, float& outGX, float& outGY) const {
        float aspect = static_cast<float>(m_width) / static_cast<float>(std::max<uint32_t>(1, m_height));
        float hUnits = GetGlassHeightUnits();
        outGX = (normU - 0.5f) * aspect * hUnits;
        outGY = (1.0f - normV) * hUnits;
    }

    bool CreateStatesAndBuffers() {
        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.ByteWidth = sizeof(FrameParams);
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_cbParams))) return false;

        D3D11_RASTERIZER_DESC rsDesc{};
        rsDesc.FillMode = D3D11_FILL_SOLID;
        rsDesc.CullMode = D3D11_CULL_NONE;
        rsDesc.DepthClipEnable = FALSE;
        if (FAILED(m_device->CreateRasterizerState(&rsDesc, &m_rsNoCull))) return false;

        D3D11_SAMPLER_DESC sampDesc{};
        sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(m_device->CreateSamplerState(&sampDesc, &m_samplerLinear))) return false;

        auto makeStructured = [&](UINT elemSize, UINT elemCount,
                                  ComPtr<ID3D11Buffer>& buf,
                                  ComPtr<ID3D11ShaderResourceView>& srv) -> bool {
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = elemSize * elemCount;
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            bd.StructureByteStride = elemSize;
            if (FAILED(m_device->CreateBuffer(&bd, nullptr, &buf))) return false;

            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_UNKNOWN;
            sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            sd.Buffer.FirstElement = 0;
            sd.Buffer.NumElements = elemCount;
            return SUCCEEDED(m_device->CreateShaderResourceView(buf.Get(), &sd, &srv));
        };

        if (!makeStructured(sizeof(GpuHeroDrop), MAX_HERO_DROPS, m_dropBuf, m_dropSrv)) return false;
        if (!makeStructured(sizeof(GpuTrailBead), MAX_TRAIL_BEADS, m_trailBuf, m_trailSrv)) return false;
        return true;
    }

    bool CreateOffscreenTargets() {
        m_halfW    = std::max<uint32_t>(1, (m_width + 1) / 2);
        m_halfH    = std::max<uint32_t>(1, (m_height + 1) / 2);
        m_quarterW = std::max<uint32_t>(1, (m_width + 3) / 4);
        m_quarterH = std::max<uint32_t>(1, (m_height + 3) / 4);
        m_sceneW   = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_width * m_renderScale)));
        m_sceneH   = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_height * m_renderScale)));

        if (!CreateHdrTarget(m_device, m_halfW, m_halfH, m_citySharpTex, m_citySharpRtv, m_citySharpSrv)) return false;
        if (!CreateHdrTarget(m_device, m_halfW, m_halfH, m_cityBokehTex, m_cityBokehRtv, m_cityBokehSrv)) return false;
        if (!CreateHdrTarget(m_device, m_quarterW, m_quarterH, m_cityMistATex, m_cityMistARtv, m_cityMistASrv)) return false;
        if (!CreateHdrTarget(m_device, m_quarterW, m_quarterH, m_cityMistBTex, m_cityMistBRtv, m_cityMistBSrv)) return false;
        if (!CreateHdrTarget(m_device, m_sceneW, m_sceneH, m_sceneHdrTex, m_sceneHdrRtv, m_sceneHdrSrv)) return false;
        return true;
    }

    bool LoadShaders(bool forceLiveRecompile) {
        auto p = [&](const wchar_t* name) { return m_shaderDir + L"\\" + name; };
        constexpr int kCommon = IDR_RAINY_HLSL_COMMON;

        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_RAINY_CSO_VS_QUAD,      p(L"city_scene.hlsl"),   IDR_RAINY_HLSL_CITY,      kCommon, "city_scene.hlsl",   "VSMain", m_vs)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_RAINY_CSO_PS_CITY,      p(L"city_scene.hlsl"),   IDR_RAINY_HLSL_CITY,      kCommon, "city_scene.hlsl",   "PSMain", m_psCity)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_RAINY_CSO_PS_BOKEH,     p(L"bokeh_blur.hlsl"),   IDR_RAINY_HLSL_BOKEH,     kCommon, "bokeh_blur.hlsl",   "PSMain", m_psBokeh)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_RAINY_CSO_PS_MIST,      p(L"mist_blur.hlsl"),    IDR_RAINY_HLSL_MIST,      kCommon, "mist_blur.hlsl",    "PSMain", m_psMist)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_RAINY_CSO_PS_GLASS,     p(L"window_glass.hlsl"), IDR_RAINY_HLSL_GLASS,     kCommon, "window_glass.hlsl", "PSMain", m_psGlass)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_RAINY_CSO_PS_COMPOSITE, p(L"composite.hlsl"),    IDR_RAINY_HLSL_COMPOSITE, kCommon, "composite.hlsl",    "PSMain", m_psComposite)) return false;
        return true;
    }

    void SpawnDrop(float x, float y, float radius, bool slidingNow) {
        for (auto& d : m_drops) {
            if (!d.alive) {
                d.alive = true;
                d.x = x;
                d.y = y;
                d.radius = radius;
                d.mass = (radius / 0.013f) * (radius / 0.013f) * (radius / 0.013f);
                d.pinThreshold = 0.78f + Rand01() * 1.05f;
                d.vx = 0.0f;
                d.vy = slidingNow ? -(0.045f + Rand01() * 0.065f) : 0.0f;
                d.sliding = slidingNow || (d.mass >= d.pinThreshold);
                d.wobblePhase = Rand01() * kTwoPi;
                d.wobbleFreq = 12.0f + Rand01() * 14.0f;
                d.seed = Rand01();
                d.trailDist = 0.0f;
                d.nextShedDist = 0.014f + Rand01() * 0.032f;
                return;
            }
        }
    }

    void InitSimulation() {
        m_drops.assign(MAX_HERO_DROPS, SimDrop{});
        m_trails.clear();
        m_trails.reserve(MAX_TRAIL_BEADS);
        m_gpuDrops.reserve(MAX_HERO_DROPS);
        m_gpuTrails.reserve(MAX_TRAIL_BEADS);
        m_spawnAccum = 0.0f;

        float aspect = static_cast<float>(m_width) / static_cast<float>(std::max<uint32_t>(1, m_height));
        float hUnits = GetGlassHeightUnits();
        float halfW = 0.5f * aspect * hUnits;

        int initialCount = std::clamp(static_cast<int>(18 + m_rainIntensity * 48.0f), 10, MAX_HERO_DROPS - 8);
        for (int i = 0; i < initialCount; ++i) {
            float x = (Rand01() * 2.0f - 1.0f) * halfW * 0.96f;
            float y = (0.10f + Rand01() * 0.88f) * hUnits;
            float r = 0.0085f + std::pow(Rand01(), 1.35f) * 0.0135f;
            bool sliding = (Rand01() < 0.38f);
            SpawnDrop(x, y, r, sliding);
        }
    }

    void OnGlassClick(float normU, float normV) {
        float gx = 0.0f, gy = 0.0f;
        ScreenToGlass(normU, normV, gx, gy);
        SpawnDrop(gx, gy, 0.015f + Rand01() * 0.006f, true);
        SpawnDrop(gx + (Rand01() - 0.5f) * 0.04f, gy + (Rand01() - 0.5f) * 0.04f, 0.010f + Rand01() * 0.005f, false);
        SpawnDrop(gx + (Rand01() - 0.5f) * 0.05f, gy + (Rand01() - 0.5f) * 0.05f, 0.009f + Rand01() * 0.004f, false);
    }

    void UpdateSimulation(float dtSec, float elapsedSec) {
        float dt = std::clamp(dtSec, 0.001f, 0.05f);
        float aspect = static_cast<float>(m_width) / static_cast<float>(std::max<uint32_t>(1, m_height));
        float hUnits = GetGlassHeightUnits();
        float halfW = 0.5f * aspect * hUnits;
        float rain = Clamp01(m_rainIntensity);

        int aliveCount = 0;
        for (const auto& d : m_drops) if (d.alive) ++aliveCount;

        int targetDrops = std::clamp(static_cast<int>(10 + rain * 72.0f), 8, MAX_HERO_DROPS);
        float spawnRate = (1.5f + rain * 13.5f) * std::clamp(aspect / 1.77f, 0.65f, 1.8f);
        m_spawnAccum += spawnRate * dt;
        while (m_spawnAccum >= 1.0f) {
            m_spawnAccum -= 1.0f;
            if (aliveCount < targetDrops) {
                float x = (Rand01() * 2.0f - 1.0f) * halfW * 0.97f;
                float y = (0.20f + std::pow(Rand01(), 0.68f) * 0.80f) * hUnits;
                float r = 0.0080f + std::pow(Rand01(), 1.45f) * 0.0125f;
                SpawnDrop(x, y, r, false);
                ++aliveCount;
            }
        }

        for (auto& d : m_drops) {
            if (!d.alive) continue;

            d.mass += (0.04f + 0.28f * rain) * dt * (0.4f + 0.8f * d.seed);
            d.radius = std::clamp(0.013f * std::cbrt(std::max(d.mass, 0.12f)), 0.0075f, 0.029f);

            if (!d.sliding) {
                if (d.mass >= d.pinThreshold) {
                    d.sliding = true;
                    d.vy = -(0.025f + Rand01() * 0.035f);
                }
            } else {
                float grav = 0.24f + 0.42f * std::clamp(d.mass, 0.5f, 3.0f);
                float maxSpeed = 0.11f + 0.19f * std::clamp((d.radius - 0.008f) / 0.020f, 0.0f, 1.0f);
                d.vy -= grav * dt;
                if (d.vy < -maxSpeed) d.vy = -maxSpeed;

                float wobble = std::sin(d.y * d.wobbleFreq + d.wobblePhase + elapsedSec * 0.6f) * 0.032f +
                               std::sin(d.y * d.wobbleFreq * 2.13f - d.wobblePhase) * 0.014f;
                d.vx = wobble * std::clamp(-d.vy * 5.0f, 0.2f, 1.2f);

                float prevX = d.x;
                float prevY = d.y;
                d.x += d.vx * dt;
                d.y += d.vy * dt;

                float stepDist = std::sqrt((d.x - prevX) * (d.x - prevX) + (d.y - prevY) * (d.y - prevY));
                d.trailDist += stepDist;

                if (d.trailDist >= d.nextShedDist) {
                    d.trailDist = 0.0f;
                    d.nextShedDist = 0.014f + std::pow(Rand01(), 0.85f) * 0.042f;
                    if (Rand01() > 0.28f) {
                        if (m_trails.size() >= MAX_TRAIL_BEADS) {
                            m_trails.erase(m_trails.begin());
                        }
                        SimTrail tb{};
                        tb.x = prevX + (Rand01() - 0.5f) * d.radius * 0.72f;
                        tb.y = prevY + d.radius * (0.35f + Rand01() * 0.45f);
                        tb.radius = std::clamp(d.radius * (0.16f + std::pow(Rand01(), 1.3f) * 0.20f), 0.0020f, 0.0054f);
                        tb.maxLife = 3.6f + Rand01() * 4.8f;
                        tb.life = tb.maxLife;
                        m_trails.push_back(tb);
                    }

                    d.mass *= 0.975f;
                    if (d.mass < 0.58f && Rand01() < 0.22f) {
                        d.sliding = false;
                        d.vx = 0.0f;
                        d.vy = 0.0f;
                        d.pinThreshold = d.mass + 0.35f + Rand01() * 0.65f;
                    }
                }

                if (d.y < -d.radius * 2.5f || std::fabs(d.x) > halfW + 0.08f) {
                    d.alive = false;
                }
            }
        }

        // Physical coalescence / merging on collision
        for (size_t i = 0; i < m_drops.size(); ++i) {
            if (!m_drops[i].alive) continue;
            for (size_t j = i + 1; j < m_drops.size(); ++j) {
                if (!m_drops[j].alive) continue;
                float dx = m_drops[i].x - m_drops[j].x;
                float dy = m_drops[i].y - m_drops[j].y;
                float touchR = (m_drops[i].radius + m_drops[j].radius) * 0.92f;
                if (dx * dx + dy * dy < touchR * touchR) {
                    SimDrop& dst = (m_drops[i].mass >= m_drops[j].mass) ? m_drops[i] : m_drops[j];
                    SimDrop& src = (m_drops[i].mass >= m_drops[j].mass) ? m_drops[j] : m_drops[i];

                    float totalM = dst.mass + src.mass;
                    dst.x = (dst.x * dst.mass + src.x * src.mass) / std::max(totalM, 1e-4f);
                    dst.y = (dst.y * dst.mass + src.y * src.mass) / std::max(totalM, 1e-4f);
                    dst.mass = std::min(totalM, 7.5f);
                    dst.radius = std::clamp(0.013f * std::cbrt(dst.mass), 0.008f, 0.030f);
                    dst.sliding = true;
                    dst.vy = std::min(dst.vy, src.vy) - 0.045f;
                    src.alive = false;
                }
            }
        }

        for (size_t i = 0; i < m_trails.size(); ) {
            m_trails[i].life -= dt;
            if (m_trails[i].life <= 0.0f) {
                m_trails[i] = m_trails.back();
                m_trails.pop_back();
            } else {
                ++i;
            }
        }

        m_gpuDrops.clear();
        for (const auto& d : m_drops) {
            if (!d.alive) continue;
            GpuHeroDrop gd{};
            gd.posX = d.x;
            gd.posY = d.y;
            gd.radius = d.radius;
            gd.stretch = 1.08f + std::clamp(-d.vy * 2.6f, 0.0f, 0.68f);
            gd.velX = d.vx;
            gd.velY = d.vy;
            gd.mass = std::clamp(d.mass * 0.65f, 0.4f, 2.2f);
            gd.seed = d.seed;
            m_gpuDrops.push_back(gd);
        }

        m_gpuTrails.clear();
        for (const auto& tb : m_trails) {
            GpuTrailBead gt{};
            gt.posX = tb.x;
            gt.posY = tb.y;
            gt.radius = tb.radius;
            gt.alpha = Smoothstep(0.0f, 0.35f, tb.life / std::max(tb.maxLife, 0.1f));
            m_gpuTrails.push_back(gt);
        }

        std::sort(m_gpuDrops.begin(), m_gpuDrops.end(),
                  [](const GpuHeroDrop& a, const GpuHeroDrop& b) { return a.posX < b.posX; });
        std::sort(m_gpuTrails.begin(), m_gpuTrails.end(),
                  [](const GpuTrailBead& a, const GpuTrailBead& b) { return a.posX < b.posX; });

        const float glassW = aspect * hUnits;
        const float dropPad = 0.052f;
        const float trailPad = 0.012f;
        for (int s = 0; s < NUM_STRIPS; ++s) {
            float xMin = ((static_cast<float>(s) / static_cast<float>(NUM_STRIPS)) - 0.5f) * glassW;
            float xMax = ((static_cast<float>(s + 1) / static_cast<float>(NUM_STRIPS)) - 0.5f) * glassW;

            auto dLo = std::lower_bound(m_gpuDrops.begin(), m_gpuDrops.end(), xMin - dropPad,
                                        [](const GpuHeroDrop& d, float val) { return d.posX < val; });
            auto dHi = std::upper_bound(m_gpuDrops.begin(), m_gpuDrops.end(), xMax + dropPad,
                                        [](float val, const GpuHeroDrop& d) { return val < d.posX; });

            auto tLo = std::lower_bound(m_gpuTrails.begin(), m_gpuTrails.end(), xMin - trailPad,
                                        [](const GpuTrailBead& t, float val) { return t.posX < val; });
            auto tHi = std::upper_bound(m_gpuTrails.begin(), m_gpuTrails.end(), xMax + trailPad,
                                        [](float val, const GpuTrailBead& t) { return val < t.posX; });

            m_stripRanges[s][0] = static_cast<uint32_t>(dLo - m_gpuDrops.begin());
            m_stripRanges[s][1] = static_cast<uint32_t>(dHi - m_gpuDrops.begin());
            m_stripRanges[s][2] = static_cast<uint32_t>(tLo - m_gpuTrails.begin());
            m_stripRanges[s][3] = static_cast<uint32_t>(tHi - m_gpuTrails.begin());
        }
    }

    void UploadDynamicGpuData() {
        if (m_dropBuf && !m_gpuDrops.empty()) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_dropBuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, m_gpuDrops.data(), m_gpuDrops.size() * sizeof(GpuHeroDrop));
                m_context->Unmap(m_dropBuf.Get(), 0);
            }
        }
        if (m_trailBuf && !m_gpuTrails.empty()) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_trailBuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, m_gpuTrails.data(), m_gpuTrails.size() * sizeof(GpuTrailBead));
                m_context->Unmap(m_trailBuf.Get(), 0);
            }
        }
    }

    void UpdateFrameParams(uint32_t targetW, uint32_t targetH, float elapsedSec, float blurRadius) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_context->Map(m_cbParams.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* p = static_cast<FrameParams*>(mapped.pData);
            float aspect = static_cast<float>(m_width) / static_cast<float>(std::max<uint32_t>(1, m_height));
            p->resolution[0] = static_cast<float>(targetW);
            p->resolution[1] = static_cast<float>(targetH);
            p->outputRes[0]  = static_cast<float>(m_width);
            p->outputRes[1]  = static_cast<float>(m_height);
            p->time          = elapsedSec;
            p->aspect        = aspect;
            p->horizonY      = ComputeHorizonY(aspect, m_taskbarShift);
            p->mood          = m_mood;
            p->rainIntensity = m_rainIntensity;
            p->glassMist     = m_glassMist;
            p->cityGlow      = m_cityGlow;
            p->dropCount     = static_cast<int32_t>(m_gpuDrops.size());
            p->trailCount    = static_cast<int32_t>(m_gpuTrails.size());
            p->blurRadius    = blurRadius;
            p->debugBorder   = 0.0f;
            p->bokehSize     = m_bokehSize;
            std::memcpy(p->stripRanges, m_stripRanges, sizeof(m_stripRanges));
            m_context->Unmap(m_cbParams.Get(), 0);
        }
    }

    void ExecuteRenderPasses(ID3D11RenderTargetView* finalRtv, uint32_t outW, uint32_t outH, float elapsedSec) {
        ID3D11Buffer* cb = m_cbParams.Get();
        ID3D11SamplerState* samp = m_samplerLinear.Get();
        ID3D11ShaderResourceView* nullSrvs[6] = {};

        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->RSSetState(m_rsNoCull.Get());
        m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        m_context->OMSetDepthStencilState(nullptr, 0);
        m_context->VSSetShader(m_vs.Get(), nullptr, 0);
        m_context->PSSetConstantBuffers(0, 1, &cb);
        m_context->PSSetSamplers(0, 1, &samp);

        // Pass 1: Crisp Night Cityscape -> m_citySharpTex (half-res RGBA16F)
        {
            UpdateFrameParams(m_halfW, m_halfH, elapsedSec, 1.0f);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(m_halfW), static_cast<float>(m_halfH), 0, 1};
            ID3D11RenderTargetView* rtv = m_citySharpRtv.Get();
            m_context->PSSetShaderResources(0, 6, nullSrvs);
            m_context->OMSetRenderTargets(1, &rtv, nullptr);
            m_context->RSSetViewports(1, &vp);
            m_context->PSSetShader(m_psCity.Get(), nullptr, 0);
            m_context->Draw(3, 0);
        }

        // Pass 2: Optical Bokeh Gather + Analytical Bokeh Discs -> m_cityBokehTex
        {
            UpdateFrameParams(m_halfW, m_halfH, elapsedSec, 1.0f);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(m_halfW), static_cast<float>(m_halfH), 0, 1};
            ID3D11RenderTargetView* rtv = m_cityBokehRtv.Get();
            ID3D11ShaderResourceView* srv = m_citySharpSrv.Get();
            m_context->OMSetRenderTargets(1, &rtv, nullptr);
            m_context->RSSetViewports(1, &vp);
            m_context->PSSetShader(m_psBokeh.Get(), nullptr, 0);
            m_context->PSSetShaderResources(0, 1, &srv);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 1, nullSrvs);
        }

        // Pass 3a & 3b: Wide Frosted Condensation Diffusion -> m_cityMistBTex
        {
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(m_quarterW), static_cast<float>(m_quarterH), 0, 1};
            m_context->RSSetViewports(1, &vp);
            m_context->PSSetShader(m_psMist.Get(), nullptr, 0);

            UpdateFrameParams(m_quarterW, m_quarterH, elapsedSec, 3.0f);
            ID3D11RenderTargetView* rtvA = m_cityMistARtv.Get();
            ID3D11ShaderResourceView* srvBokeh = m_cityBokehSrv.Get();
            m_context->OMSetRenderTargets(1, &rtvA, nullptr);
            m_context->PSSetShaderResources(0, 1, &srvBokeh);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 1, nullSrvs);

            UpdateFrameParams(m_quarterW, m_quarterH, elapsedSec, 5.4f);
            ID3D11RenderTargetView* rtvB = m_cityMistBRtv.Get();
            ID3D11ShaderResourceView* srvA = m_cityMistASrv.Get();
            m_context->OMSetRenderTargets(1, &rtvB, nullptr);
            m_context->PSSetShaderResources(0, 1, &srvA);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 1, nullSrvs);
        }

        // Pass 4: Full-Res Rainy Windowpane Glass & Refracting Raindrops -> m_sceneHdrTex
        {
            UpdateFrameParams(m_sceneW, m_sceneH, elapsedSec, 1.0f);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(m_sceneW), static_cast<float>(m_sceneH), 0, 1};
            ID3D11RenderTargetView* rtv = m_sceneHdrRtv.Get();
            ID3D11ShaderResourceView* srvs[5] = {
                m_citySharpSrv.Get(),
                m_cityBokehSrv.Get(),
                m_cityMistBSrv.Get(),
                m_dropSrv.Get(),
                m_trailSrv.Get()
            };
            m_context->OMSetRenderTargets(1, &rtv, nullptr);
            m_context->RSSetViewports(1, &vp);
            m_context->PSSetShader(m_psGlass.Get(), nullptr, 0);
            m_context->PSSetShaderResources(0, 5, srvs);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 5, nullSrvs);
        }

        // Pass 5: HDR Glow Bloom + ACES Filmic Tonemap + IGN Dithering -> finalRtv
        {
            UpdateFrameParams(outW, outH, elapsedSec, 1.0f);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(outW), static_cast<float>(outH), 0, 1};
            ID3D11ShaderResourceView* srvHdr = m_sceneHdrSrv.Get();
            m_context->OMSetRenderTargets(1, &finalRtv, nullptr);
            m_context->RSSetViewports(1, &vp);
            m_context->PSSetShader(m_psComposite.Get(), nullptr, 0);
            m_context->PSSetShaderResources(0, 1, &srvHdr);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 1, nullSrvs);
        }
    }

    SceneDescriptor m_desc{};

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    uint32_t m_width = 1920, m_height = 1080;
    uint32_t m_halfW = 960, m_halfH = 540;
    uint32_t m_quarterW = 480, m_quarterH = 270;
    uint32_t m_sceneW = 1920, m_sceneH = 1080;
    float m_renderScale = 1.0f;
    float m_taskbarShift = 0.0f;
    std::wstring m_shaderDir;
    bool m_soundForceOff = false;

    int   m_mood = 0;
    float m_rainIntensity = 0.65f;
    float m_glassMist = 0.52f;
    float m_cityGlow = 0.56f;
    float m_bokehSize = 0.55f;
    bool  m_soundEnabled = false;
    float m_soundVolume = 0.48f;

    ComPtr<ID3D11Texture2D> m_citySharpTex, m_cityBokehTex, m_cityMistATex, m_cityMistBTex, m_sceneHdrTex;
    ComPtr<ID3D11RenderTargetView> m_citySharpRtv, m_cityBokehRtv, m_cityMistARtv, m_cityMistBRtv, m_sceneHdrRtv;
    ComPtr<ID3D11ShaderResourceView> m_citySharpSrv, m_cityBokehSrv, m_cityMistASrv, m_cityMistBSrv, m_sceneHdrSrv;

    ComPtr<ID3D11Buffer> m_dropBuf, m_trailBuf;
    ComPtr<ID3D11ShaderResourceView> m_dropSrv, m_trailSrv;

    ComPtr<ID3D11VertexShader> m_vs;
    ComPtr<ID3D11PixelShader>  m_psCity, m_psBokeh, m_psMist, m_psGlass, m_psComposite;

    ComPtr<ID3D11Buffer> m_cbParams;
    ComPtr<ID3D11RasterizerState> m_rsNoCull;
    ComPtr<ID3D11SamplerState> m_samplerLinear;

    std::vector<SimDrop> m_drops;
    std::vector<SimTrail> m_trails;
    std::vector<GpuHeroDrop> m_gpuDrops;
    std::vector<GpuTrailBead> m_gpuTrails;
    uint32_t m_stripRanges[NUM_STRIPS][4]{};
    uint32_t m_rngState = 0x5A17C93Du;
    float m_spawnAccum = 0.0f;
    float m_simTime = 0.0f;

    StereoRainSynth m_synth;
    WasapiAudioEngine m_audio;
};

} // namespace

std::unique_ptr<IWallpaperScene> CreateRainyWindowScene() {
    return std::make_unique<RainyWindowScene>();
}

} // namespace suite

// scenes/fireworks/fireworks_scene.cpp
// New Year Fireworks plugin scene for LiveWallpaperSuite:
//   - 3 unmistakable iconic skylines: Sydney (Harbour Bridge + Opera House),
//     Hong Kong (Bank of China Tower + Two IFC + HKCEC + Victoria Harbour),
//     Paris (Eiffel Tower + Arc de Triomphe + Seine)
//   - Real-time dynamic firework flash rim-lighting & shimmering water reflections
//   - 3D ballistic trajectories with air drag & gentle harbor breeze:
//     Chrysanthemum, Weeping Golden Willow, Dual-Core Peony, Palm w/ Silver Strobe,
//     and Crackling Crossette shells with GPU-instanced HDR streaks & firelit smoke
//   - Single-click bare night sky launches a firework bursting where clicked
//   - Procedural stereo distant firework audio (whoosh, warm distant boom, crackle tail)
//     built cleanly on suite::WasapiAudioEngine
//   - Build-time FXC /O3 precompiled .cso shaders (<1.5ms GPU @ 1080p)

#include "core/d3d_utils.h"
#include "core/desktop_host.h"
#include "core/wallpaper_scene.h"
#include "core/wasapi_audio.h"
#include "scenes/fireworks/resources.h"
#include "scenes/scene_registry.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

constexpr uint32_t MAX_SPARKS = 3200;
constexpr uint32_t MAX_SMOKE  = 140;
constexpr uint32_t MAX_ROCKETS = 24;
constexpr uint32_t MAX_FLASHES = 8;

struct alignas(16) FrameCBData {
    float resTime[4];     // resW, resH, time, aspect
    float viewInfo[4];    // horizonY, zoom, cityId, taskbarFrac
    float settings[4];    // fireworkIntensity, skylineGlow, starDensity, frameIdx
    float postParams[4];  // blurX, blurY, bloomIntensity, reflectionPass
    float flashPos[8][4]; // wx, wy, intensity, radius
    float flashCol[8][4]; // r, g, b, unused
};

struct ParticleInstanceGpu {
    float posPrev[4]; // currX, currY, prevX, prevY
    float colInt[4];  // r, g, b, alpha/core
    float meta[4];    // size, life01, seed, strobeFreq
};

enum class ShellType : int {
    Chrysanthemum = 0,
    GoldenWillow  = 1,
    DualCorePeony = 2,
    PalmStrobe    = 3,
    Crossette     = 4
};

struct Rgb {
    float r, g, b;
};

struct PalettePair {
    Rgb primary;
    Rgb secondary;
    Rgb accent;
};

static const PalettePair kPalettes[8] = {
    // 0: Ruby Crimson & Imperial Gold
    { {2.65f, 0.08f, 0.16f}, {2.65f, 1.48f, 0.08f}, {2.85f, 0.35f, 0.42f} },
    // 1: Electric Cyan & Royal Violet
    { {0.06f, 2.10f, 2.75f}, {1.65f, 0.12f, 2.70f}, {0.35f, 2.45f, 2.90f} },
    // 2: Sunset Tangerine & Ruby Rose
    { {2.70f, 0.45f, 0.05f}, {2.60f, 0.10f, 0.65f}, {2.85f, 1.35f, 0.12f} },
    // 3: Emerald Jade & Electric Cyan
    { {0.08f, 2.45f, 0.65f}, {0.06f, 1.95f, 2.65f}, {0.45f, 2.75f, 1.15f} },
    // 4: Sapphire Blue & Rose Magenta
    { {0.10f, 0.68f, 2.85f}, {2.65f, 0.10f, 1.25f}, {1.85f, 0.32f, 2.85f} },
    // 5: Imperial Kamuro Gold & Deep Amber
    { {2.65f, 1.52f, 0.10f}, {2.40f, 0.68f, 0.05f}, {2.85f, 2.05f, 0.38f} },
    // 6: Hot Magenta & Turquoise Aqua
    { {2.65f, 0.14f, 1.35f}, {0.06f, 2.25f, 2.10f}, {2.85f, 0.52f, 1.75f} },
    // 7: Turquoise Aqua & Imperial Gold
    { {0.05f, 2.30f, 2.05f}, {2.65f, 1.45f, 0.08f}, {0.32f, 2.65f, 2.35f} }
};

struct RocketState {
    bool active = false;
    float x = 0.0f, y = 0.0f;
    float prevX = 0.0f, prevY = 0.0f;
    float vx = 0.0f, vy = 0.0f;
    float targetY = 0.65f;
    float age = 0.0f;
    float fuseTime = 1.0f;
    float sizeScale = 1.0f;
    float tailAccum = 0.0f;
    ShellType type = ShellType::Chrysanthemum;
    int paletteIdx = 0;
};

struct SparkState {
    bool active = false;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float prevX = 0.0f, prevY = 0.0f;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    float drag = 1.8f;
    float gravity = 0.24f;
    float age = 0.0f;
    float maxAge = 1.6f;
    float size = 0.008f;
    float brightness = 1.0f;
    float seed = 0.5f;
    float strobeFreq = 0.0f;
    Rgb colStart{1.0f, 1.0f, 1.0f};
    Rgb colEnd{1.0f, 0.5f, 0.2f};
    bool isCrossette = false;
    bool hasSplit = false;
    float splitTime = 0.65f;
    bool leavesEmber = false;
    float emberAccum = 0.0f;
};

struct SmokeState {
    bool active = false;
    float x = 0.0f, y = 0.0f;
    float vx = 0.0f, vy = 0.0f;
    float age = 0.0f;
    float maxAge = 3.2f;
    float size = 0.14f;
    float growRate = 0.06f;
    float seed = 0.5f;
    float alpha = 0.08f;
    Rgb tint{0.4f, 0.35f, 0.3f};
};

struct FlashLight {
    bool active = false;
    float x = 0.0f, y = 0.0f;
    float intensity = 0.0f;
    float radius = 0.35f;
    float age = 0.0f;
    float maxAge = 1.1f;
    Rgb col{1.0f, 0.8f, 0.5f};
};

// =========================================================================
// Procedural Stereo Distant Fireworks Audio Synth (via WasapiAudioEngine)
// =========================================================================
struct FwAudioRng {
    uint64_t state;
    explicit FwAudioRng(uint64_t s) : state(s ? s : 0x9E3779B97F4A7C15ULL) {}
    uint32_t NextU32() {
        uint64_t x = state;
        x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
        state = x;
        return static_cast<uint32_t>((x * 0x2545F4914F6CDD1DULL) >> 32);
    }
    float Next01() { return static_cast<float>(NextU32() >> 8) * (1.0f / 16777216.0f); }
    float NextSigned() { return Next01() * 2.0f - 1.0f; }
};

struct FwWhooshVoice {
    bool active = false;
    float age = 0.0f;
    float dur = 0.65f;
    float panL = 0.7f, panR = 0.7f;
    float lp1 = 0.0f, lp2 = 0.0f;
    float hp = 0.0f;
    FwAudioRng rng{1};

    void Start(float pan, uint32_t seed) {
        active = true;
        age = 0.0f;
        rng = FwAudioRng(seed * 0xBF58476D1CE4E5B9ULL + 17ULL);
        dur = 0.50f + rng.Next01() * 0.35f;
        float p = std::clamp(pan, -0.78f, 0.78f);
        float ang = (p * 0.5f + 0.5f) * 1.5707963f;
        panL = std::cos(ang);
        panR = std::sin(ang);
        lp1 = lp2 = hp = 0.0f;
    }

    void Render(float sr, float& outL, float& outR) {
        if (!active) return;
        float dt = 1.0f / sr;
        age += dt;
        if (age >= dur) { active = false; return; }

        float t = age / dur;
        float env = std::sin(t * kPi) * (1.0f - t * 0.35f);
        float white = rng.NextSigned();

        // Soft airy rising bandpass whoosh (650 Hz -> 1850 Hz)
        float cutoff = 650.0f + t * 1150.0f;
        float a = std::clamp(1.0f - std::exp(-kTwoPi * cutoff / sr), 0.01f, 0.45f);
        lp1 += a * (white - lp1);
        float aLow = std::clamp(1.0f - std::exp(-kTwoPi * 360.0f / sr), 0.005f, 0.25f);
        hp += aLow * (lp1 - hp);
        float band = lp1 - hp;

        float s = band * env * 0.14f;
        outL += s * panL;
        outR += s * panR;
    }
};

struct FwBurstVoice {
    bool active = false;
    float age = 0.0f;
    float delaySec = 0.18f;
    float maxAge = 2.1f;
    float gain = 1.0f;
    float panL = 0.7f, panR = 0.7f;
    float thumpFreq = 62.0f;
    double thumpPhase = 0.0;
    float boomLP1 = 0.0f, boomLP2 = 0.0f;
    float washLP = 0.0f;
    bool hasCrackle = false;
    float crackleTimer = 0.0f;
    float crackleEnv = 0.0f;
    float cracklePanL = 0.7f, cracklePanR = 0.7f;
    FwAudioRng rng{1};

    void Start(float pan, float intensity, bool crackle, uint32_t seed) {
        active = true;
        age = 0.0f;
        rng = FwAudioRng(seed * 0x94D049BB133111EBULL + 31ULL);
        // Subtle natural speed-of-sound delay across the harbor!
        delaySec = 0.10f + rng.Next01() * 0.16f;
        maxAge = 2.25f;
        gain = std::clamp(intensity, 0.45f, 1.25f);
        hasCrackle = crackle;
        crackleTimer = 0.0f;
        crackleEnv = 0.0f;

        float p = std::clamp(pan, -0.80f, 0.80f);
        float ang = (p * 0.5f + 0.5f) * 1.5707963f;
        panL = std::cos(ang);
        panR = std::sin(ang);

        thumpFreq = 46.0f + rng.Next01() * 32.0f;
        thumpPhase = 0.0;
        boomLP1 = boomLP2 = washLP = 0.0f;
    }

    void Render(float sr, float& outL, float& outR) {
        if (!active) return;
        float dt = 1.0f / sr;
        age += dt;
        if (age >= maxAge) { active = false; return; }
        if (age < delaySec) return;

        float t = age - delaySec;
        float white = rng.NextSigned();

        // 1. Warm resonant distant low-end burst thump (pitch drops slightly like outdoor cannon boom)
        float fInst = thumpFreq * (0.62f + 0.38f * std::exp(-t * 10.0f));
        thumpPhase += 6.283185307179586 * fInst * dt;
        float thumpEnv = (1.0f - std::exp(-t * 110.0f)) * std::exp(-t * 6.8f);
        float thump = static_cast<float>(std::sin(thumpPhase)) * thumpEnv * 0.48f;

        // 2. Soft low-passed burst pop + harbor air-reverb rumble tail
        float cPop = std::clamp(1.0f - std::exp(-kTwoPi * (320.0f + 420.0f * std::exp(-t * 14.0f)) / sr), 0.005f, 0.42f);
        boomLP1 += cPop * (white - boomLP1);
        boomLP2 += cPop * (boomLP1 - boomLP2);
        float popEnv = (1.0f - std::exp(-t * 180.0f)) * std::exp(-t * 11.5f);

        float cWash = std::clamp(1.0f - std::exp(-kTwoPi * 190.0f / sr), 0.002f, 0.25f);
        washLP += cWash * (white - washLP);
        float washEnv = (1.0f - std::exp(-t * 18.0f)) * std::exp(-t * 2.15f);

        float mainMono = (thump + boomLP2 * popEnv * 0.72f + washLP * washEnv * 0.38f) * gain;
        outL += mainMono * panL;
        outR += mainMono * panR;

        // 3. Delicate sparkling crackle tail (for Crossette & Strobe shells)
        if (hasCrackle && t > 0.24f && t < 1.55f) {
            float tailFade = std::sin(Clamp01((t - 0.24f) / 1.31f) * kPi);
            crackleTimer -= dt;
            if (crackleTimer <= 0.0f) {
                crackleTimer = 0.018f + rng.Next01() * 0.055f;
                crackleEnv = (0.08f + rng.Next01() * 0.14f) * tailFade * gain;
                float cp = std::clamp((panR - panL) * 0.45f + rng.NextSigned() * 0.38f, -0.82f, 0.82f);
                float ca = (cp * 0.5f + 0.5f) * 1.5707963f;
                cracklePanL = std::cos(ca);
                cracklePanR = std::sin(ca);
            }
            if (crackleEnv > 1e-4f) {
                float snap = white * crackleEnv;
                outL += snap * cracklePanL;
                outR += snap * cracklePanR;
                crackleEnv *= std::exp(-dt * 240.0f);
            }
        }
    }
};

struct FireworksAudioSynth {
    static constexpr int MAX_WHOOSH = 6;
    static constexpr int MAX_BURSTS = 10;

    struct Event {
        bool isBurst = true;
        float pan = 0.0f;
        float intensity = 1.0f;
        bool crackle = false;
        uint32_t seed = 1;
    };

    std::mutex queueMutex;
    std::vector<Event> queue;
    std::atomic<uint32_t> seq{1};

    FwWhooshVoice whooshes[MAX_WHOOSH]{};
    FwBurstVoice bursts[MAX_BURSTS]{};
    int nextWhoosh = 0;
    int nextBurst = 0;

    void QueueLaunch(float pan) {
        Event e{};
        e.isBurst = false;
        e.pan = pan;
        e.seed = seq.fetch_add(1, std::memory_order_relaxed) * 2654435761u ^ static_cast<uint32_t>(GetTickCount64());
        std::lock_guard<std::mutex> lock(queueMutex);
        if (queue.size() < 16) queue.push_back(e);
    }

    void QueueBurst(float pan, float intensity, bool crackle) {
        Event e{};
        e.isBurst = true;
        e.pan = pan;
        e.intensity = intensity;
        e.crackle = crackle;
        e.seed = seq.fetch_add(1, std::memory_order_relaxed) * 2654435761u ^ static_cast<uint32_t>(GetTickCount64());
        std::lock_guard<std::mutex> lock(queueMutex);
        if (queue.size() < 16) queue.push_back(e);
    }

    void Clear() {
        std::lock_guard<std::mutex> lock(queueMutex);
        queue.clear();
    }

    void Fill(float* stereoOut, uint32_t frames, uint32_t sampleRate) {
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            for (const auto& e : queue) {
                if (!e.isBurst) {
                    whooshes[nextWhoosh].Start(e.pan, e.seed);
                    nextWhoosh = (nextWhoosh + 1) % MAX_WHOOSH;
                } else {
                    bursts[nextBurst].Start(e.pan, e.intensity, e.crackle, e.seed);
                    nextBurst = (nextBurst + 1) % MAX_BURSTS;
                }
            }
            queue.clear();
        }

        const float srF = static_cast<float>(std::max<uint32_t>(8000, sampleRate));
        for (uint32_t f = 0; f < frames; ++f) {
            float l = 0.0f, r = 0.0f;
            for (int i = 0; i < MAX_WHOOSH; ++i) whooshes[i].Render(srF, l, r);
            for (int i = 0; i < MAX_BURSTS; ++i) bursts[i].Render(srF, l, r);
            // Soft warm master limiter (WasapiAudioEngine applies perceptual vol*vol)
            stereoOut[f * 2 + 0] = std::tanh(l * 0.85f);
            stereoOut[f * 2 + 1] = std::tanh(r * 0.85f);
        }
    }
};

// =========================================================================
// FireworksScene Plugin Implementation
// =========================================================================
class FireworksScene final : public IWallpaperScene {
public:
    FireworksScene() { BuildDescriptor(); }
    ~FireworksScene() override { Shutdown(); }

    const SceneDescriptor& Descriptor() const override { return m_desc; }

    bool Init(const SceneInitContext& ctx, const SceneParams& initialParams) override {
        Shutdown();
        auto t0 = std::chrono::steady_clock::now();

        m_device = ctx.device;
        m_context = ctx.context;
        m_width = std::max<uint32_t>(1, ctx.width);
        m_height = std::max<uint32_t>(1, ctx.height);
        m_renderScale = std::clamp(ctx.renderScale, 0.25f, 1.0f);
        m_taskbarBottomFrac = std::clamp(ctx.taskbarBottomFrac, 0.0f, 0.14f);
        m_taskbarOffsetNdc = std::clamp(ctx.taskbarOffsetNdc, -0.14f, 0.14f);
        m_shaderDir = ctx.shaderDir;
        m_soundForceOff = ctx.soundForceOff;
        m_rngState = 0x20270101u;
        m_simTime = 0.0f;
        m_frameCount = 0;

        ReadParams(initialParams);

        if (!CreateStatesAndBuffers()) return false;
        if (!CreateOffscreenTargets()) return false;
        if (!LoadShaders(false)) return false;

        InitSimulation();
        // Warm up briefly so a balanced jewel-tone New Year's salvo blooms cleanly from frame 1!
        m_audioMutedForWarmup = true;
        SeedCelebrationSalvo();
        for (int i = 0; i < 36; ++i) {
            StepSimulation(1.0f / 60.0f);
        }
        m_audioMutedForWarmup = false;

        m_audio.Start([this](float* buf, uint32_t frames, uint32_t sr) {
            m_synth.Fill(buf, frames, sr);
        });
        ApplyParams(initialParams, false);

        auto t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        wchar_t logBuf[160]{};
        swprintf_s(logBuf, L"FireworksScene::Init total=%.1fms (%ux%u)", ms, m_width, m_height);
        Logger::Info(logBuf);
        return true;
    }

    bool Resize(uint32_t width, uint32_t height, float taskbarBottomFrac, float taskbarOffsetNdc) override {
        m_taskbarBottomFrac = std::clamp(taskbarBottomFrac, 0.0f, 0.14f);
        m_taskbarOffsetNdc = std::clamp(taskbarOffsetNdc, -0.14f, 0.14f);
        if (width == 0 || height == 0) return true;
        bool sizeChanged = (width != m_width || height != m_height);
        m_width = width;
        m_height = height;
        if (!sizeChanged) return true;
        return CreateOffscreenTargets();
    }

    bool ReloadShaders() override {
        return LoadShaders(true);
    }

    void ApplyParams(const SceneParams& params, bool audioSystemPaused) override {
        ReadParams(params);
        m_audio.SetVolume(m_soundVolume);
        m_audio.SetSystemPaused(audioSystemPaused);
        m_audio.SetEnabled(!m_soundForceOff && m_soundEnabled);
    }

    void OnReset(SceneParams& params) override {
        params = MakeDefaultParams(m_desc);
        ReadParams(params);
    }

    void SetAudioSystemPaused(bool paused) override {
        m_audio.SetSystemPaused(paused);
    }

    bool IsAudioAutoMuted() const override {
        return m_audio.IsAutoMuted();
    }

    void OnDesktopInput(const DesktopInputEvent& ev, SceneParams& /*params*/, bool& /*outParamsDirty*/) override {
        if (ev.type == DesktopInputType::Click) {
            float wx = 0.0f, wy = 0.0f;
            ScreenUVToWorldCpu(ev.u, ev.v, wx, wy);
            // Launch a celebratory rocket bursting right where the user clicked in the night sky!
            if (wy > 0.16f) {
                LaunchRocketTo(wx, std::clamp(wy, 0.28f, GetWorldMaxY() * 0.90f), 1.08f, true);
            }
        }
    }

    void HandlePreviewArgs(const std::vector<std::wstring>& args, SceneParams& params) override {
        for (const auto& raw : args) {
            std::wstring a = raw;
            std::transform(a.begin(), a.end(), a.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (a.rfind(L"--city=", 0) == 0 || a.rfind(L"--mood=", 0) == 0) {
                std::wstring v = a.substr(a.find(L'=') + 1);
                if (v == L"sydney")                          params.Set("CitySkyline", 0.0f);
                else if (v == L"hk" || v == L"hongkong")     params.Set("CitySkyline", 1.0f);
                else if (v == L"paris")                      params.Set("CitySkyline", 2.0f);
            } else if (a.rfind(L"--intensity=", 0) == 0) {
                params.Set("FireworkIntensity", Clamp01(static_cast<float>(_wtof(a.substr(12).c_str()))));
            } else if (a.rfind(L"--glow=", 0) == 0) {
                params.Set("SkylineGlow", Clamp01(static_cast<float>(_wtof(a.substr(7).c_str()))));
            } else if (a.rfind(L"--stars=", 0) == 0) {
                params.Set("StarDensity", Clamp01(static_cast<float>(_wtof(a.substr(8).c_str()))));
            }
        }
    }

    void StepSimulation(float dtSec) override {
        float dt = std::clamp(dtSec, 0.001f, 0.05f);
        m_simTime += dt;
        UpdateSimulation(dt);
    }

    void UpdateAndRender(ID3D11RenderTargetView* backBufferRtv,
                         uint32_t outW, uint32_t outH,
                         float dtSec, float /*elapsedSec*/) override {
        if (!m_context || !backBufferRtv || !m_vsFullscreen || !m_psSkyline) return;
        StepSimulation(dtSec);
        RenderScenePasses(backBufferRtv, outW, outH);
    }

    void Shutdown() override {
        m_audio.Shutdown();
        m_synth.Clear();
        m_samplerLinear.Reset();
        m_bsAlpha.Reset();
        m_bsAdditive.Reset();
        m_rsNoCull.Reset();
        m_smokeInstVb.Reset();
        m_sparkInstVb.Reset();
        m_cbFrame.Reset();
        m_ilParticles.Reset();
        m_psComposite.Reset();
        m_psBlur.Reset();
        m_psBrightPass.Reset();
        m_psSmoke.Reset();
        m_psSparks.Reset();
        m_psSkyline.Reset();
        m_vsParticles.Reset();
        m_vsFullscreen.Reset();
        m_bloomSrvB.Reset(); m_bloomRtvB.Reset(); m_bloomTexB.Reset();
        m_bloomSrvA.Reset(); m_bloomRtvA.Reset(); m_bloomTexA.Reset();
        m_sceneHdrSrv.Reset(); m_sceneHdrRtv.Reset(); m_sceneHdrTex.Reset();
        m_device = nullptr;
        m_context = nullptr;
    }

private:
    void BuildDescriptor() {
        m_desc.id = SceneId::Fireworks;
        m_desc.key = "fireworks";
        m_desc.shortLabel = L"Fireworks";
        m_desc.displayName = L"New Year Fireworks";
        m_desc.interactionHint = L"Click night sky to launch a firework";

        m_desc.controls = {
            ControlSpec::MakePillGroup("CitySkyline", L"", 0, {
                {L"Sydney",    true, 0.98f, 0.78f, 0.34f},
                {L"Hong Kong", true, 0.34f, 0.86f, 1.00f},
                {L"Paris",     true, 1.00f, 0.68f, 0.38f},
            }, 0),
            ControlSpec::MakeSlider("FireworkIntensity", L"Firework Intensity", 0.48f, false, 0, "",
                [](float v, const SceneParams&) -> std::wstring {
                    if (v < 0.03f) return L"Calm";
                    if (v > 0.95f) return L"Finale";
                    wchar_t b[16]{};
                    swprintf_s(b, L"%d%%", static_cast<int>(std::lround(v * 100.0f)));
                    return b;
                }),
            ControlSpec::MakeSlider("SkylineGlow", L"Skyline Glow", 0.68f, false, 0),
            ControlSpec::MakeSlider("StarDensity", L"Star Density", 0.62f, false, 0, "",
                [](float v, const SceneParams&) -> std::wstring {
                    if (v < 0.02f) return L"Off";
                    wchar_t b[16]{};
                    swprintf_s(b, L"%d%%", static_cast<int>(std::lround(v * 100.0f)));
                    return b;
                }),
            ControlSpec::MakeToggle("FireworksSound", L"Fireworks Sound", true,
                L"On • distant harbor bursts & crackle (auto-ducks)",
                L"Off • silent midnight sky",
                L"Auto-muted while other apps play audio",
                1, true),
            ControlSpec::MakeSlider("SoundVolume", L"Sound Volume", 0.45f, false, 1, "FireworksSound"),
        };
    }

    void ReadParams(const SceneParams& p) {
        m_cityId            = std::clamp(p.GetInt("CitySkyline", 0), 0, 2);
        m_fireworkIntensity = Clamp01(p.Get("FireworkIntensity", 0.48f));
        m_skylineGlow       = Clamp01(p.Get("SkylineGlow", 0.68f));
        m_starDensity       = Clamp01(p.Get("StarDensity", 0.62f));
        m_soundEnabled      = p.GetBool("FireworksSound", true);
        m_soundVolume       = Clamp01(p.Get("SoundVolume", 0.45f));
    }

    float Rand01() {
        m_rngState += 0x6D2B79F5u;
        uint32_t t = (m_rngState ^ (m_rngState >> 15)) * (1u | m_rngState);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return static_cast<float>(t ^ (t >> 14)) / 4294967296.0f;
    }

    float RandSigned() { return Rand01() * 2.0f - 1.0f; }

    void ComputeViewParams(float& outAspect, float& outHorizonY, float& outZoom) const {
        outAspect = static_cast<float>(std::max<uint32_t>(1, m_width)) / static_cast<float>(std::max<uint32_t>(1, m_height));
        float portraitT = 1.0f - Smoothstep(0.55f, 1.30f, outAspect);
        float ultraT    = Smoothstep(2.15f, 3.55f, outAspect);
        // Keep skyline waterline cleanly above the Windows taskbar across all aspects!
        outHorizonY = std::clamp(0.245f + 0.030f * portraitT + 0.020f * ultraT + m_taskbarOffsetNdc * 0.72f, 0.20f, 0.38f);
        // Isotropic zoom lifts vertical sky room on portrait so full landmark ensemble fits cleanly
        outZoom = 1.0f + 0.66f * portraitT;
    }

    float GetWorldHalfX() const {
        float aspect, horizonY, zoom;
        ComputeViewParams(aspect, horizonY, zoom);
        float skyH = std::max(0.35f, 1.0f - horizonY);
        return (0.5f * aspect / skyH) * zoom;
    }

    float GetWorldMaxY() const {
        float aspect, horizonY, zoom;
        ComputeViewParams(aspect, horizonY, zoom);
        return zoom;
    }

    void ScreenUVToWorldCpu(float u, float v, float& outX, float& outY) const {
        float aspect, horizonY, zoom;
        ComputeViewParams(aspect, horizonY, zoom);
        float skyH = std::max(0.35f, 1.0f - horizonY);
        float sy = 1.0f - v;
        outY = ((sy - horizonY) / skyH) * zoom;
        outX = ((u - 0.5f) * aspect / skyH) * zoom;
    }

    bool CreateStatesAndBuffers() {
        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = sizeof(FrameCBData);
        cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(m_device->CreateBuffer(&cbd, nullptr, &m_cbFrame))) return false;

        auto makeInstVb = [&](uint32_t count, ComPtr<ID3D11Buffer>& out) {
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = count * sizeof(ParticleInstanceGpu);
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            return SUCCEEDED(m_device->CreateBuffer(&bd, nullptr, &out));
        };
        if (!makeInstVb(MAX_SPARKS + MAX_ROCKETS, m_sparkInstVb)) return false;
        if (!makeInstVb(MAX_SMOKE, m_smokeInstVb)) return false;

        D3D11_RASTERIZER_DESC rsd{};
        rsd.FillMode = D3D11_FILL_SOLID;
        rsd.CullMode = D3D11_CULL_NONE;
        rsd.DepthClipEnable = FALSE;
        if (FAILED(m_device->CreateRasterizerState(&rsd, &m_rsNoCull))) return false;

        D3D11_BLEND_DESC bsd{};
        bsd.RenderTarget[0].BlendEnable = TRUE;
        bsd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bsd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bsd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(m_device->CreateBlendState(&bsd, &m_bsAdditive))) return false;

        bsd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bsd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bsd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        if (FAILED(m_device->CreateBlendState(&bsd, &m_bsAlpha))) return false;

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        return SUCCEEDED(m_device->CreateSamplerState(&sd, &m_samplerLinear));
    }

    bool CreateOffscreenTargets() {
        m_sceneW = std::max<uint32_t>(64, static_cast<uint32_t>(std::lround(m_width * m_renderScale)));
        m_sceneH = std::max<uint32_t>(64, static_cast<uint32_t>(std::lround(m_height * m_renderScale)));
        m_bloomW = std::max<uint32_t>(32, m_sceneW / 2);
        m_bloomH = std::max<uint32_t>(32, m_sceneH / 2);

        if (!CreateHdrTarget(m_device, m_sceneW, m_sceneH, m_sceneHdrTex, m_sceneHdrRtv, m_sceneHdrSrv)) return false;
        if (!CreateHdrTarget(m_device, m_bloomW, m_bloomH, m_bloomTexA, m_bloomRtvA, m_bloomSrvA)) return false;
        if (!CreateHdrTarget(m_device, m_bloomW, m_bloomH, m_bloomTexB, m_bloomRtvB, m_bloomSrvB)) return false;
        return true;
    }

    bool LoadShaders(bool forceLiveRecompile) {
        auto p = [&](const wchar_t* name) { return m_shaderDir + L"\\" + name; };
        constexpr int kCommon = IDR_FIREWORKS_HLSL_COMMON;

        ShaderBytes vsPartBytes;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_FIREWORKS_CSO_VS_FULLSCREEN, p(L"skyline.hlsl"),   IDR_FIREWORKS_HLSL_SKYLINE,   kCommon, "skyline.hlsl",   "VSFullscreen", m_vsFullscreen)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_FIREWORKS_CSO_PS_SKYLINE,    p(L"skyline.hlsl"),   IDR_FIREWORKS_HLSL_SKYLINE,   kCommon, "skyline.hlsl",   "PSSkyline",    m_psSkyline)) return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_FIREWORKS_CSO_VS_PARTICLES,  p(L"particles.hlsl"), IDR_FIREWORKS_HLSL_PARTICLES, kCommon, "particles.hlsl", "VSParticles",  m_vsParticles, &vsPartBytes)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_FIREWORKS_CSO_PS_SPARKS,     p(L"particles.hlsl"), IDR_FIREWORKS_HLSL_PARTICLES, kCommon, "particles.hlsl", "PSSparks",     m_psSparks)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_FIREWORKS_CSO_PS_SMOKE,      p(L"particles.hlsl"), IDR_FIREWORKS_HLSL_PARTICLES, kCommon, "particles.hlsl", "PSSmoke",      m_psSmoke)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_FIREWORKS_CSO_PS_BRIGHTPASS, p(L"post.hlsl"),      IDR_FIREWORKS_HLSL_POST,      kCommon, "post.hlsl",      "PSBrightPass", m_psBrightPass)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_FIREWORKS_CSO_PS_BLUR,       p(L"post.hlsl"),      IDR_FIREWORKS_HLSL_POST,      kCommon, "post.hlsl",      "PSBlur",       m_psBlur)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_FIREWORKS_CSO_PS_COMPOSITE,  p(L"post.hlsl"),      IDR_FIREWORKS_HLSL_POST,      kCommon, "post.hlsl",      "PSComposite",  m_psComposite)) return false;

        D3D11_INPUT_ELEMENT_DESC partLayout[] = {
            {"INST", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0,  0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"INST", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"INST", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        };
        return SUCCEEDED(m_device->CreateInputLayout(partLayout, 3, vsPartBytes.ptr, vsPartBytes.size, &m_ilParticles));
    }

    void InitSimulation() {
        m_rockets.assign(MAX_ROCKETS, RocketState{});
        m_sparks.assign(MAX_SPARKS, SparkState{});
        m_smoke.assign(MAX_SMOKE, SmokeState{});
        m_flashes.fill(FlashLight{});
        m_nextSparkSlot = 0;
        m_nextSmokeSlot = 0;
        m_nextFlashSlot = 0;
        m_launchTimer = 0.25f;
    }

    void SeedCelebrationSalvo() {
        float halfX = GetWorldHalfX();
        float maxY = GetWorldMaxY();
        // Hero balanced opening bursts so frame 1 & previews bloom with unmistakable jewel-tone variety!
        float span = std::min(halfX * 0.74f, 1.35f);
        DetonateShell(-span * 0.56f, maxY * 0.63f, ShellType::Chrysanthemum, 1, 1.04f); // Electric Cyan -> Royal Violet
        DetonateShell( span * 0.46f, maxY * 0.67f, ShellType::DualCorePeony, 0, 1.02f); // Ruby Crimson & Imperial Gold
        DetonateShell( span * 0.00f, maxY * 0.76f, ShellType::GoldenWillow,  5, 1.00f); // Weeping Imperial Gold
        if (halfX > 1.55f) {
            DetonateShell(-halfX * 0.70f, maxY * 0.65f, ShellType::Crossette,  3, 1.00f); // Emerald Jade & Cyan
            DetonateShell( halfX * 0.68f, maxY * 0.62f, ShellType::DualCorePeony, 4, 1.00f); // Sapphire & Rose Magenta
        }
        LaunchRocketTo(span * 0.68f, maxY * 0.62f, 0.96f, false);
    }

    SparkState& AllocSpark() {
        for (uint32_t k = 0; k < 24; ++k) {
            uint32_t idx = (m_nextSparkSlot + k) % MAX_SPARKS;
            if (!m_sparks[idx].active) {
                m_nextSparkSlot = (idx + 1) % MAX_SPARKS;
                return m_sparks[idx];
            }
        }
        uint32_t idx = m_nextSparkSlot;
        m_nextSparkSlot = (m_nextSparkSlot + 1) % MAX_SPARKS;
        return m_sparks[idx];
    }

    SmokeState& AllocSmoke() {
        uint32_t idx = m_nextSmokeSlot;
        m_nextSmokeSlot = (m_nextSmokeSlot + 1) % MAX_SMOKE;
        return m_smoke[idx];
    }

    void SpawnFlash(float x, float y, float radius, float intensity, Rgb col) {
        auto& f = m_flashes[m_nextFlashSlot];
        m_nextFlashSlot = (m_nextFlashSlot + 1) % MAX_FLASHES;
        f.active = true;
        f.x = x;
        f.y = y;
        f.radius = radius;
        f.intensity = intensity;
        f.age = 0.0f;
        f.maxAge = 1.05f;
        f.col = col;
    }

    void LaunchRocketTo(float targetX, float targetY, float sizeScale, bool fromClick) {
        RocketState* slot = nullptr;
        for (auto& r : m_rockets) {
            if (!r.active) { slot = &r; break; }
        }
        if (!slot) slot = &m_rockets[0];

        float launchX = targetX + (fromClick ? RandSigned() * 0.06f : RandSigned() * 0.14f);
        float launchY = 0.02f;
        float fuse = fromClick ? (0.52f + Rand01() * 0.18f) : (0.78f + Rand01() * 0.34f);
        float grav = 0.28f;

        slot->active = true;
        slot->x = slot->prevX = launchX;
        slot->y = slot->prevY = launchY;
        slot->vx = (targetX - launchX) / fuse;
        slot->vy = (targetY - launchY + 0.5f * grav * fuse * fuse) / fuse;
        slot->targetY = targetY;
        slot->age = 0.0f;
        slot->fuseTime = fuse;
        slot->sizeScale = sizeScale;
        slot->tailAccum = 0.0f;
        slot->type = static_cast<ShellType>(static_cast<int>(Rand01() * 5.0f) % 5);
        slot->paletteIdx = static_cast<int>(Rand01() * 8.0f) % 8;

        if (!m_audioMutedForWarmup && m_audio.IsEnabled()) {
            float halfX = std::max(0.5f, GetWorldHalfX());
            m_synth.QueueLaunch(std::clamp(launchX / halfX, -0.8f, 0.8f));
        }
    }

    void DetonateShell(float cx, float cy, ShellType type, int palIdx, float sizeScale) {
        const auto& pal = kPalettes[palIdx % 8];
        float s = sizeScale;

        // 1. Dynamic real-time flash light illuminating clouds, skyline landmarks & water!
        SpawnFlash(cx, cy, 0.36f * s, 1.35f, pal.primary);

        // 2. Delicate transient firelit smoke puffs at burst center
        for (int k = 0; k < 3; ++k) {
            auto& sm = AllocSmoke();
            sm.active = true;
            sm.x = cx + RandSigned() * 0.04f;
            sm.y = cy + RandSigned() * 0.04f;
            sm.vx = 0.014f + RandSigned() * 0.016f;
            sm.vy = 0.012f + Rand01() * 0.015f;
            sm.age = 0.0f;
            sm.maxAge = 2.6f + Rand01() * 1.6f;
            sm.size = (0.095f + Rand01() * 0.065f) * s;
            sm.growRate = 0.048f * s;
            sm.seed = Rand01();
            sm.alpha = 0.065f;
            sm.tint = {
                0.04f + pal.primary.r * 0.09f,
                0.04f + pal.primary.g * 0.09f,
                0.05f + pal.primary.b * 0.09f
            };
        }

        // Helper: sample uniform random unit vector on 3D sphere -> natural volumetric perspective shell!
        auto randSphereDir = [&](float& dx, float& dy, float& dz) {
            float z = RandSigned();
            float phi = Rand01() * kTwoPi;
            float rXY = std::sqrt(std::max(0.0f, 1.0f - z * z));
            dx = rXY * std::cos(phi);
            dy = rXY * std::sin(phi);
            dz = z;
        };

        bool hasCrackleAudio = false;

        if (type == ShellType::Chrysanthemum) {
            int count = 148;
            for (int i = 0; i < count; ++i) {
                auto& sp = AllocSpark();
                float dx, dy, dz;
                randSphereDir(dx, dy, dz);
                float speed = (0.42f + Rand01() * 0.08f) * s;
                sp.active = true;
                sp.x = sp.prevX = cx;
                sp.y = sp.prevY = cy;
                sp.z = 0.0f;
                sp.vx = dx * speed;
                sp.vy = dy * speed;
                sp.vz = dz * speed;
                sp.drag = 1.65f + Rand01() * 0.35f;
                sp.gravity = 0.21f;
                sp.age = 0.0f;
                sp.maxAge = 1.45f + Rand01() * 0.45f;
                sp.size = (0.0038f + Rand01() * 0.0018f) * s;
                sp.brightness = 1.15f;
                sp.seed = Rand01();
                sp.strobeFreq = 0.0f;
                sp.colStart = pal.primary;
                sp.colEnd = pal.secondary;
                sp.isCrossette = false;
                sp.hasSplit = false;
                sp.leavesEmber = (i % 3 == 0);
                sp.emberAccum = 0.0f;
            }
        } else if (type == ShellType::GoldenWillow) {
            // Weeping Golden Willow / Kamuro: heavy high-drag gold streamers drooping gracefully!
            int count = 160;
            Rgb goldHi{2.65f, 1.55f, 0.12f};
            Rgb goldEmber{2.25f, 0.62f, 0.04f};
            for (int i = 0; i < count; ++i) {
                auto& sp = AllocSpark();
                float dx, dy, dz;
                randSphereDir(dx, dy, dz);
                float speed = (0.34f + Rand01() * 0.16f) * s;
                sp.active = true;
                sp.x = sp.prevX = cx;
                sp.y = sp.prevY = cy;
                sp.z = 0.0f;
                sp.vx = dx * speed;
                sp.vy = dy * speed + 0.04f;
                sp.vz = dz * speed;
                sp.drag = 1.95f + Rand01() * 0.40f;
                sp.gravity = 0.26f;
                sp.age = 0.0f;
                sp.maxAge = 2.15f + Rand01() * 0.65f;
                sp.size = (0.0036f + Rand01() * 0.0016f) * s;
                sp.brightness = 1.10f;
                sp.seed = Rand01();
                sp.strobeFreq = (i % 4 == 0) ? (14.0f + Rand01() * 10.0f) : 0.0f;
                sp.colStart = goldHi;
                sp.colEnd = goldEmber;
                sp.isCrossette = false;
                sp.hasSplit = false;
                sp.leavesEmber = (i % 2 == 0);
                sp.emberAccum = 0.0f;
            }
        } else if (type == ShellType::DualCorePeony) {
            // Inner bright core ring + outer contrasting vivid shell!
            for (int i = 0; i < 68; ++i) {
                auto& sp = AllocSpark();
                float dx, dy, dz;
                randSphereDir(dx, dy, dz);
                float speed = (0.22f + Rand01() * 0.035f) * s;
                sp.active = true;
                sp.x = sp.prevX = cx; sp.y = sp.prevY = cy; sp.z = 0.0f;
                sp.vx = dx * speed; sp.vy = dy * speed; sp.vz = dz * speed;
                sp.drag = 1.85f; sp.gravity = 0.17f;
                sp.age = 0.0f; sp.maxAge = 1.25f + Rand01() * 0.30f;
                sp.size = 0.0042f * s; sp.brightness = 1.20f; sp.seed = Rand01();
                sp.strobeFreq = 0.0f;
                sp.colStart = pal.accent;
                sp.colEnd = pal.secondary;
                sp.isCrossette = false; sp.hasSplit = false; sp.leavesEmber = false;
            }
            for (int i = 0; i < 120; ++i) {
                auto& sp = AllocSpark();
                float dx, dy, dz;
                randSphereDir(dx, dy, dz);
                float speed = (0.45f + Rand01() * 0.06f) * s;
                sp.active = true;
                sp.x = sp.prevX = cx; sp.y = sp.prevY = cy; sp.z = 0.0f;
                sp.vx = dx * speed; sp.vy = dy * speed; sp.vz = dz * speed;
                sp.drag = 1.55f; sp.gravity = 0.21f;
                sp.age = 0.0f; sp.maxAge = 1.55f + Rand01() * 0.40f;
                sp.size = 0.0044f * s; sp.brightness = 1.18f; sp.seed = Rand01();
                sp.strobeFreq = 0.0f;
                sp.colStart = pal.primary;
                sp.colEnd = pal.primary;
                sp.isCrossette = false; sp.hasSplit = false; sp.leavesEmber = false;
            }
        } else if (type == ShellType::PalmStrobe) {
            hasCrackleAudio = true;
            // 12 thick bold golden palm fronds
            int fronds = 12;
            for (int f = 0; f < fronds; ++f) {
                float ang = (static_cast<float>(f) / static_cast<float>(fronds)) * kTwoPi + RandSigned() * 0.14f;
                float elev = 0.65f + Rand01() * 0.35f;
                float dx = std::cos(ang) * elev;
                float dy = std::sin(ang) * elev;
                for (int k = 0; k < 4; ++k) {
                    auto& sp = AllocSpark();
                    float spd = (0.36f + k * 0.048f) * s;
                    sp.active = true;
                    sp.x = sp.prevX = cx; sp.y = sp.prevY = cy; sp.z = 0.0f;
                    sp.vx = dx * spd + RandSigned() * 0.015f;
                    sp.vy = dy * spd + RandSigned() * 0.015f;
                    sp.vz = RandSigned() * 0.08f;
                    sp.drag = 1.50f; sp.gravity = 0.26f;
                    sp.age = 0.0f; sp.maxAge = 1.50f + Rand01() * 0.35f;
                    sp.size = (0.0058f - k * 0.0007f) * s; sp.brightness = 1.25f; sp.seed = Rand01();
                    sp.strobeFreq = 0.0f;
                    sp.colStart = {2.70f, 1.55f, 0.12f};
                    sp.colEnd = {2.25f, 0.65f, 0.05f};
                    sp.isCrossette = false; sp.hasSplit = false; sp.leavesEmber = true; sp.emberAccum = 0.0f;
                }
            }
            // 84 twinkling silver-white & jewel strobing glitter stars!
            for (int i = 0; i < 84; ++i) {
                auto& sp = AllocSpark();
                float dx, dy, dz;
                randSphereDir(dx, dy, dz);
                float speed = (0.24f + Rand01() * 0.18f) * s;
                sp.active = true;
                sp.x = sp.prevX = cx; sp.y = sp.prevY = cy; sp.z = 0.0f;
                sp.vx = dx * speed; sp.vy = dy * speed; sp.vz = dz * speed;
                sp.drag = 2.10f; sp.gravity = 0.16f;
                sp.age = 0.0f; sp.maxAge = 1.90f + Rand01() * 0.60f;
                sp.size = 0.0038f * s; sp.brightness = 1.05f; sp.seed = Rand01();
                sp.strobeFreq = 22.0f + Rand01() * 18.0f;
                sp.colStart = {2.20f, 2.45f, 2.85f};
                sp.colEnd = pal.secondary;
                sp.isCrossette = false; sp.hasSplit = false; sp.leavesEmber = false;
            }
        } else {
            // Crackling Crossette: 22 bright comets that split mid-air into mini-bursts!
            hasCrackleAudio = true;
            for (int i = 0; i < 22; ++i) {
                auto& sp = AllocSpark();
                float dx, dy, dz;
                randSphereDir(dx, dy, dz);
                float speed = (0.38f + Rand01() * 0.08f) * s;
                sp.active = true;
                sp.x = sp.prevX = cx; sp.y = sp.prevY = cy; sp.z = 0.0f;
                sp.vx = dx * speed; sp.vy = dy * speed; sp.vz = dz * speed;
                sp.drag = 1.45f; sp.gravity = 0.21f;
                sp.age = 0.0f; sp.maxAge = 1.15f;
                sp.size = 0.0062f * s; sp.brightness = 1.30f; sp.seed = Rand01();
                sp.strobeFreq = 0.0f;
                sp.colStart = pal.primary;
                sp.colEnd = pal.accent;
                sp.isCrossette = true;
                sp.hasSplit = false;
                sp.splitTime = 0.44f + Rand01() * 0.18f;
                sp.leavesEmber = true;
                sp.emberAccum = 0.0f;
            }
        }

        if (!m_audioMutedForWarmup && m_audio.IsEnabled()) {
            float halfX = std::max(0.5f, GetWorldHalfX());
            m_synth.QueueBurst(std::clamp(cx / halfX, -0.8f, 0.8f), 0.72f + 0.35f * s, hasCrackleAudio);
        }
    }

    void UpdateSimulation(float dt) {
        const float breezeX = 0.014f + 0.008f * std::sin(m_simTime * 0.35f);
        const float halfX = GetWorldHalfX();
        const float maxY = GetWorldMaxY();

        // 1. Periodic autonomous celebratory launches scaled by Firework Intensity
        float cadence = 0.42f + 3.10f * m_fireworkIntensity; // bursts/sec (0.42 calm .. 3.5 grand finale!)
        // Scale slightly wider on 32:9 ultrawide so the whole harbor stays festive
        float aspectBoost = std::clamp(halfX / 1.20f, 0.85f, 1.55f);
        m_launchTimer -= dt * cadence * aspectBoost;
        if (m_launchTimer <= 0.0f) {
            m_launchTimer = 0.65f + Rand01() * 0.85f;
            float spanX = halfX * 0.82f;
            float tx = RandSigned() * spanX;
            // Bias bursts gracefully above landmarks while keeping upper-left desktop icon strip calm
            float ty = maxY * (0.48f + Rand01() * 0.34f);
            float sz = 0.78f + Rand01() * 0.42f;
            LaunchRocketTo(tx, ty, sz, false);

            // Occasional synchronized twin salvo at higher intensity!
            if (m_fireworkIntensity > 0.55f && Rand01() < (m_fireworkIntensity - 0.45f) * 0.75f) {
                LaunchRocketTo(-tx * (0.7f + Rand01() * 0.3f), maxY * (0.50f + Rand01() * 0.30f), 0.82f + Rand01() * 0.32f, false);
            }
        }

        // 2. Step rising rockets + golden ascending spark tails
        for (auto& r : m_rockets) {
            if (!r.active) continue;
            r.age += dt;
            r.prevX = r.x;
            r.prevY = r.y;
            r.vx += breezeX * 0.35f * dt;
            r.vy -= 0.28f * dt;
            r.x += r.vx * dt;
            r.y += r.vy * dt;

            r.tailAccum += dt * 42.0f;
            while (r.tailAccum >= 1.0f) {
                r.tailAccum -= 1.0f;
                auto& sp = AllocSpark();
                sp.active = true;
                sp.x = sp.prevX = r.x + RandSigned() * 0.004f;
                sp.y = sp.prevY = r.y - 0.008f;
                sp.z = 0.0f;
                sp.vx = -r.vx * 0.14f + RandSigned() * 0.025f;
                sp.vy = -r.vy * 0.14f - 0.02f;
                sp.vz = 0.0f;
                sp.drag = 3.2f;
                sp.gravity = 0.18f;
                sp.age = 0.0f;
                sp.maxAge = 0.26f + Rand01() * 0.18f;
                sp.size = 0.0042f;
                sp.brightness = 0.85f;
                sp.seed = Rand01();
                sp.strobeFreq = 0.0f;
                sp.colStart = {3.2f, 2.2f, 0.85f};
                sp.colEnd = {1.8f, 0.65f, 0.15f};
                sp.isCrossette = false;
                sp.hasSplit = false;
                sp.leavesEmber = false;
            }

            if (r.age >= r.fuseTime || r.y >= r.targetY) {
                DetonateShell(r.x, r.y, r.type, r.paletteIdx, r.sizeScale);
                r.active = false;
            }
        }

        // 3. Step all 3D ballistic sparks + Crossette splits + willow trailing embers
        for (uint32_t i = 0; i < MAX_SPARKS; ++i) {
            auto& sp = m_sparks[i];
            if (!sp.active) continue;

            sp.age += dt;
            if (sp.age >= sp.maxAge || sp.y < -0.02f) {
                sp.active = false;
                continue;
            }

            // Crossette mid-air split into 6 crackling sub-stars!
            if (sp.isCrossette && !sp.hasSplit && sp.age >= sp.splitTime) {
                sp.hasSplit = true;
                sp.active = false;
                for (int k = 0; k < 6; ++k) {
                    auto& sub = AllocSpark();
                    float a = (static_cast<float>(k) / 6.0f) * kTwoPi + RandSigned() * 0.25f;
                    float v = 0.12f + Rand01() * 0.08f;
                    sub.active = true;
                    sub.x = sub.prevX = sp.x;
                    sub.y = sub.prevY = sp.y;
                    sub.z = sp.z;
                    sub.vx = sp.vx * 0.35f + std::cos(a) * v;
                    sub.vy = sp.vy * 0.35f + std::sin(a) * v;
                    sub.vz = RandSigned() * 0.05f;
                    sub.drag = 2.4f;
                    sub.gravity = 0.22f;
                    sub.age = 0.0f;
                    sub.maxAge = 0.55f + Rand01() * 0.35f;
                    sub.size = 0.0058f;
                    sub.brightness = 1.25f;
                    sub.seed = Rand01();
                    sub.strobeFreq = 26.0f + Rand01() * 14.0f;
                    sub.colStart = sp.colStart;
                    sub.colEnd = sp.colEnd;
                    sub.isCrossette = false;
                    sub.hasSplit = true;
                    sub.leavesEmber = false;
                }
                continue;
            }

            float prevX = sp.x;
            float prevY = sp.y;
            float damp = std::exp(-sp.drag * dt);
            sp.vx = sp.vx * damp + breezeX * dt;
            sp.vy = sp.vy * damp - sp.gravity * dt;
            sp.vz = sp.vz * damp;
            sp.x += sp.vx * dt;
            sp.y += sp.vy * dt;
            sp.z += sp.vz * dt;

            // Smooth long luminous motion-blur filament trail!
            float trailStretch = sp.leavesEmber ? 11.5f : 8.5f;
            sp.prevX = sp.x - (sp.x - prevX) * trailStretch;
            sp.prevY = sp.y - (sp.y - prevY) * trailStretch;

            // Subtle trailing gold micro-embers behind willow / palm / crossette streaks
            if (sp.leavesEmber && sp.age < sp.maxAge * 0.72f) {
                sp.emberAccum += dt * 11.0f;
                if (sp.emberAccum >= 1.0f) {
                    sp.emberAccum -= 1.0f;
                    auto& em = AllocSpark();
                    em.active = true;
                    em.x = em.prevX = sp.x;
                    em.y = em.prevY = sp.y;
                    em.z = sp.z;
                    em.vx = sp.vx * 0.15f + RandSigned() * 0.014f;
                    em.vy = sp.vy * 0.15f - 0.015f;
                    em.vz = 0.0f;
                    em.drag = 3.5f;
                    em.gravity = 0.14f;
                    em.age = 0.0f;
                    em.maxAge = 0.28f + Rand01() * 0.22f;
                    em.size = 0.0036f;
                    em.brightness = 0.55f;
                    em.seed = Rand01();
                    em.strobeFreq = 0.0f;
                    em.colStart = sp.colStart;
                    em.colEnd = sp.colEnd;
                    em.isCrossette = false;
                    em.hasSplit = false;
                    em.leavesEmber = false;
                }
            }
        }

        // 4. Step firelit smoke puffs
        for (auto& sm : m_smoke) {
            if (!sm.active) continue;
            sm.age += dt;
            if (sm.age >= sm.maxAge) { sm.active = false; continue; }
            sm.x += (sm.vx + breezeX) * dt;
            sm.y += sm.vy * dt;
            sm.size += sm.growRate * dt;
        }

        // 5. Decay dynamic flash lights
        for (auto& fl : m_flashes) {
            if (!fl.active) continue;
            fl.age += dt;
            if (fl.age >= fl.maxAge) { fl.active = false; fl.intensity = 0.0f; continue; }
            float t = fl.age / fl.maxAge;
            fl.intensity = 1.35f * std::exp(-t * 3.8f) * (1.0f - t);
        }
    }

    void UploadParticleBuffers() {
        m_activeSparkCount = 0;
        D3D11_MAPPED_SUBRESOURCE ms{};
        if (SUCCEEDED(m_context->Map(m_sparkInstVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            auto* dst = static_cast<ParticleInstanceGpu*>(ms.pData);

            // Upload rising rockets as slender glowing golden comets
            for (const auto& r : m_rockets) {
                if (!r.active) continue;
                auto& g = dst[m_activeSparkCount++];
                g.posPrev[0] = r.x;
                g.posPrev[1] = r.y;
                g.posPrev[2] = r.x - (r.x - r.prevX) * 7.5f;
                g.posPrev[3] = r.y - (r.y - r.prevY) * 7.5f;
                g.colInt[0] = 3.6f; g.colInt[1] = 2.45f; g.colInt[2] = 0.95f; g.colInt[3] = 0.95f;
                g.meta[0] = 0.0042f; g.meta[1] = 0.0f; g.meta[2] = 0.5f; g.meta[3] = 0.0f;
            }

            // Upload active burst sparks
            for (const auto& sp : m_sparks) {
                if (!sp.active) continue;
                float life = Clamp01(sp.age / std::max(0.01f, sp.maxAge));
                float fade = std::pow(1.0f - life, 1.35f) * Smoothstep(0.0f, 0.05f, life + 0.02f);
                if (fade <= 0.005f) continue;

                float colorMix = Smoothstep(0.18f, 0.85f, life);
                float r = (sp.colStart.r + (sp.colEnd.r - sp.colStart.r) * colorMix) * sp.brightness * fade;
                float gCol = (sp.colStart.g + (sp.colEnd.g - sp.colStart.g) * colorMix) * sp.brightness * fade;
                float b = (sp.colStart.b + (sp.colEnd.b - sp.colStart.b) * colorMix) * sp.brightness * fade;

                auto& out = dst[m_activeSparkCount++];
                out.posPrev[0] = sp.x;
                out.posPrev[1] = sp.y;
                out.posPrev[2] = sp.prevX;
                out.posPrev[3] = sp.prevY;
                out.colInt[0] = r;
                out.colInt[1] = gCol;
                out.colInt[2] = b;
                out.colInt[3] = fade;
                out.meta[0] = sp.size * (0.72f + 0.28f * (1.0f - life));
                out.meta[1] = life;
                out.meta[2] = sp.seed;
                out.meta[3] = sp.strobeFreq;
            }
            m_context->Unmap(m_sparkInstVb.Get(), 0);
        }

        m_activeSmokeCount = 0;
        if (SUCCEEDED(m_context->Map(m_smokeInstVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            auto* dst = static_cast<ParticleInstanceGpu*>(ms.pData);
            for (const auto& sm : m_smoke) {
                if (!sm.active) continue;
                float life = Clamp01(sm.age / std::max(0.01f, sm.maxAge));
                float fade = Smoothstep(0.0f, 0.12f, life) * (1.0f - Smoothstep(0.25f, 1.0f, life));
                if (fade <= 0.004f) continue;

                // Smoke briefly glows warmly from initial burst, then cools into subtle midnight haze
                float flashLit = std::exp(-life * 4.5f);
                auto& out = dst[m_activeSmokeCount++];
                out.posPrev[0] = sm.x;
                out.posPrev[1] = sm.y;
                out.posPrev[2] = sm.x;
                out.posPrev[3] = sm.y;
                out.colInt[0] = 0.028f + sm.tint.r * flashLit;
                out.colInt[1] = 0.032f + sm.tint.g * flashLit;
                out.colInt[2] = 0.048f + sm.tint.b * flashLit;
                out.colInt[3] = sm.alpha * fade;
                out.meta[0] = sm.size;
                out.meta[1] = life;
                out.meta[2] = sm.seed;
                out.meta[3] = 0.0f;
            }
            m_context->Unmap(m_smokeInstVb.Get(), 0);
        }
    }

    void RenderScenePasses(ID3D11RenderTargetView* targetRtv, uint32_t outW, uint32_t outH) {
        float aspect, horizonY, zoom;
        ComputeViewParams(aspect, horizonY, zoom);

        auto updateCB = [&](uint32_t resW, uint32_t resH, float blurX, float blurY, float bloomInt, float reflPass) {
            FrameCBData cb{};
            cb.resTime[0] = static_cast<float>(resW);
            cb.resTime[1] = static_cast<float>(resH);
            cb.resTime[2] = m_simTime;
            cb.resTime[3] = aspect;
            cb.viewInfo[0] = horizonY;
            cb.viewInfo[1] = zoom;
            cb.viewInfo[2] = static_cast<float>(m_cityId);
            cb.viewInfo[3] = m_taskbarBottomFrac;
            cb.settings[0] = m_fireworkIntensity;
            cb.settings[1] = m_skylineGlow;
            cb.settings[2] = m_starDensity;
            cb.settings[3] = static_cast<float>(m_frameCount & 1023u);
            cb.postParams[0] = blurX;
            cb.postParams[1] = blurY;
            cb.postParams[2] = bloomInt;
            cb.postParams[3] = reflPass;
            for (uint32_t i = 0; i < MAX_FLASHES; ++i) {
                if (m_flashes[i].active) {
                    cb.flashPos[i][0] = m_flashes[i].x;
                    cb.flashPos[i][1] = m_flashes[i].y;
                    cb.flashPos[i][2] = m_flashes[i].intensity;
                    cb.flashPos[i][3] = m_flashes[i].radius;
                    cb.flashCol[i][0] = m_flashes[i].col.r;
                    cb.flashCol[i][1] = m_flashes[i].col.g;
                    cb.flashCol[i][2] = m_flashes[i].col.b;
                }
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_cbFrame.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &cb, sizeof(cb));
                m_context->Unmap(m_cbFrame.Get(), 0);
            }
        };

        UploadParticleBuffers();

        ID3D11Buffer* cbs[1] = { m_cbFrame.Get() };
        ID3D11SamplerState* samps[1] = { m_samplerLinear.Get() };
        ID3D11ShaderResourceView* nullSrvs[2] = { nullptr, nullptr };

        m_context->VSSetConstantBuffers(0, 1, cbs);
        m_context->PSSetConstantBuffers(0, 1, cbs);
        m_context->PSSetSamplers(0, 1, samps);
        m_context->RSSetState(m_rsNoCull.Get());
        m_context->OMSetDepthStencilState(nullptr, 0);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        // PASS 1: Midnight Sky + Iconic City Skyline + Harbor Water -> m_sceneHdrRtv
        {
            updateCB(m_sceneW, m_sceneH, 0.0f, 0.0f, 0.42f, 0.0f);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(m_sceneW), static_cast<float>(m_sceneH), 0.0f, 1.0f};
            ID3D11RenderTargetView* rtv = m_sceneHdrRtv.Get();
            m_context->PSSetShaderResources(0, 2, nullSrvs);
            m_context->OMSetRenderTargets(1, &rtv, nullptr);
            m_context->RSSetViewports(1, &vp);
            m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
            m_context->IASetInputLayout(nullptr);
            m_context->VSSetShader(m_vsFullscreen.Get(), nullptr, 0);
            m_context->PSSetShader(m_psSkyline.Get(), nullptr, 0);
            m_context->Draw(3, 0);

            // PASS 1b: Delicate Firelit Smoke Puffs (Alpha-Blended)
            UINT stride = sizeof(ParticleInstanceGpu), offset = 0;
            m_context->IASetInputLayout(m_ilParticles.Get());
            m_context->VSSetShader(m_vsParticles.Get(), nullptr, 0);
            if (m_activeSmokeCount > 0) {
                ID3D11Buffer* vb = m_smokeInstVb.Get();
                m_context->OMSetBlendState(m_bsAlpha.Get(), nullptr, 0xFFFFFFFF);
                m_context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                m_context->PSSetShader(m_psSmoke.Get(), nullptr, 0);
                m_context->DrawInstanced(6, m_activeSmokeCount, 0, 0);
            }

            // PASS 1c: GPU-Instanced HDR Firework Streaks & Rockets (Sky Pass + Mirrored Water Reflection Pass!)
            if (m_activeSparkCount > 0) {
                ID3D11Buffer* vb = m_sparkInstVb.Get();
                m_context->OMSetBlendState(m_bsAdditive.Get(), nullptr, 0xFFFFFFFF);
                m_context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                m_context->PSSetShader(m_psSparks.Get(), nullptr, 0);
                m_context->DrawInstanced(6, m_activeSparkCount, 0, 0);

                // Mirrored rippled harbor reflection of live firework sparks!
                updateCB(m_sceneW, m_sceneH, 0.0f, 0.0f, 0.42f, 1.0f);
                m_context->DrawInstanced(6, m_activeSparkCount, 0, 0);
            }
        }

        // PASS 2: Half-Resolution Separable HDR Bloom (2 scales for ultra-fast <1.2ms GPU!)
        {
            D3D11_VIEWPORT vpBloom{0, 0, static_cast<float>(m_bloomW), static_cast<float>(m_bloomH), 0.0f, 1.0f};
            m_context->RSSetViewports(1, &vpBloom);
            m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
            m_context->IASetInputLayout(nullptr);
            m_context->VSSetShader(m_vsFullscreen.Get(), nullptr, 0);

            updateCB(m_sceneW, m_sceneH, 0.0f, 0.0f, 0.42f, 0.0f);
            ID3D11RenderTargetView* rtvA = m_bloomRtvA.Get();
            ID3D11ShaderResourceView* srvScene = m_sceneHdrSrv.Get();
            m_context->OMSetRenderTargets(1, &rtvA, nullptr);
            m_context->PSSetShaderResources(0, 1, &srvScene);
            m_context->PSSetShader(m_psBrightPass.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 2, nullSrvs);

            const float blurScales[2] = { 1.35f, 3.10f };
            m_context->PSSetShader(m_psBlur.Get(), nullptr, 0);
            for (float sc : blurScales) {
                ID3D11RenderTargetView* rtvB = m_bloomRtvB.Get();
                ID3D11ShaderResourceView* srvA = m_bloomSrvA.Get();
                m_context->OMSetRenderTargets(1, &rtvB, nullptr);
                m_context->PSSetShaderResources(0, 1, &srvA);
                updateCB(m_bloomW, m_bloomH, sc / static_cast<float>(m_bloomW), 0.0f, 0.42f, 0.0f);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 2, nullSrvs);

                m_context->OMSetRenderTargets(1, &rtvA, nullptr);
                ID3D11ShaderResourceView* srvB = m_bloomSrvB.Get();
                m_context->PSSetShaderResources(0, 1, &srvB);
                updateCB(m_bloomW, m_bloomH, 0.0f, sc / static_cast<float>(m_bloomH), 0.42f, 0.0f);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 2, nullSrvs);
            }
        }

        // PASS 3: Final ACES Filmic Composite + IGN Dither -> BackBuffer
        {
            updateCB(outW, outH, 0.0f, 0.0f, 0.44f, 0.0f);
            D3D11_VIEWPORT vpOut{0, 0, static_cast<float>(outW), static_cast<float>(outH), 0.0f, 1.0f};
            m_context->OMSetRenderTargets(1, &targetRtv, nullptr);
            m_context->RSSetViewports(1, &vpOut);
            ID3D11ShaderResourceView* srvs[2] = { m_sceneHdrSrv.Get(), m_bloomSrvA.Get() };
            m_context->PSSetShaderResources(0, 2, srvs);
            m_context->PSSetShader(m_psComposite.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 2, nullSrvs);
        }

        ++m_frameCount;
    }

    SceneDescriptor m_desc{};

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    uint32_t m_width = 1920, m_height = 1080;
    uint32_t m_sceneW = 1920, m_sceneH = 1080;
    uint32_t m_bloomW = 960, m_bloomH = 540;
    float m_renderScale = 1.0f;
    float m_taskbarBottomFrac = 0.0f;
    float m_taskbarOffsetNdc = 0.0f;
    std::wstring m_shaderDir;
    bool m_soundForceOff = false;
    bool m_audioMutedForWarmup = false;

    int   m_cityId = 0;
    float m_fireworkIntensity = 0.48f;
    float m_skylineGlow = 0.68f;
    float m_starDensity = 0.62f;
    bool  m_soundEnabled = true;
    float m_soundVolume = 0.45f;

    ComPtr<ID3D11Texture2D> m_sceneHdrTex, m_bloomTexA, m_bloomTexB;
    ComPtr<ID3D11RenderTargetView> m_sceneHdrRtv, m_bloomRtvA, m_bloomRtvB;
    ComPtr<ID3D11ShaderResourceView> m_sceneHdrSrv, m_bloomSrvA, m_bloomSrvB;

    ComPtr<ID3D11VertexShader> m_vsFullscreen, m_vsParticles;
    ComPtr<ID3D11PixelShader>  m_psSkyline, m_psSparks, m_psSmoke, m_psBrightPass, m_psBlur, m_psComposite;
    ComPtr<ID3D11InputLayout>  m_ilParticles;

    ComPtr<ID3D11Buffer> m_cbFrame, m_sparkInstVb, m_smokeInstVb;
    ComPtr<ID3D11RasterizerState> m_rsNoCull;
    ComPtr<ID3D11BlendState> m_bsAdditive, m_bsAlpha;
    ComPtr<ID3D11SamplerState> m_samplerLinear;

    std::vector<RocketState> m_rockets;
    std::vector<SparkState> m_sparks;
    std::vector<SmokeState> m_smoke;
    std::array<FlashLight, MAX_FLASHES> m_flashes{};
    uint32_t m_nextSparkSlot = 0;
    uint32_t m_nextSmokeSlot = 0;
    uint32_t m_nextFlashSlot = 0;
    uint32_t m_activeSparkCount = 0;
    uint32_t m_activeSmokeCount = 0;

    float m_simTime = 0.0f;
    float m_launchTimer = 0.25f;
    uint32_t m_rngState = 0x20270101u;
    uint64_t m_frameCount = 0;

    FireworksAudioSynth m_synth;
    WasapiAudioEngine m_audio;
};

} // namespace

std::unique_ptr<IWallpaperScene> CreateFireworksScene() {
    return std::make_unique<FireworksScene>();
}

} // namespace suite

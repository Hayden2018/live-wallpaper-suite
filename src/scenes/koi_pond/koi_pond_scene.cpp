// scenes/koi_pond/koi_pond_scene.cpp
// Ported 3D Nishikigoi Koi Pond plugin scene for LiveWallpaperSuite:
//   - 3-pass HDR top-down 3D pond (Optical-DoF riverbed + articulated 3D koi +
//     240x150 2D wave-equation refracted/reflected water + sculpted lily pads & 4-whorl lotuses)
//   - Sunlit / Golden / Moonlit lighting moods + River Sand / Dark Pebbles floor styles
//   - Fish Density (1..16 koi), Lily Pad Density (0..12 pads, ~1:1 lotus), Rain Intensity
//   - Hover Ripples toggle + Stone Splash Sound toggle & volume via core::WasapiAudioEngine
//   - Draggable lily pads with elastic pad-to-pad collisions & visible snap-back,
//     click water splash, and double-click feed koi
//   - Build-time FXC /O3 precompiled .cso shaders with live disk Reload Shaders

#include "core/d3d_utils.h"
#include "core/desktop_host.h"
#include "core/wallpaper_scene.h"
#include "core/wasapi_audio.h"
#include "scenes/koi_pond/resources.h"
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

constexpr int MAX_KOI  = 16;
constexpr int MAX_PADS = 12;
constexpr int SIM_W    = 240;
constexpr int SIM_H    = 150;
constexpr float POND_HALF_X = 12.5f;
constexpr float POND_HALF_Y = 8.0f;

inline int FishDensityToCount(float density01) {
    float c = Clamp01(density01);
    return 1 + static_cast<int>(c * 15.0f + 0.5f);
}

inline int LilyPadDensityToCount(float density01) {
    float c = Clamp01(density01);
    return static_cast<int>(c * 12.0f + 0.5f);
}

struct alignas(16) FrameCBData {
    float vp[16];
    float resolutionTime[4];
    float pondInfo[4];
    float eyePos[4];
    float lightDir[4];
    float sunColor[4];
    float ambient[4];
    float absorb[4];
    float scatter[4];
    float skyZenith[4];
    float skyHorizon[4];
    float canopyDark[4];
    float canopyLit[4];
    float koiShadows[16][4];
    float koiDepths[16][4];
    float padShadows[12][4];
};

struct alignas(16) ObjectCBData {
    float posScale[4];
    float motion[4];
    float extra[4];
    float baseColor[4];
    float patchColor[4];
    float accentColor[4];
    float finColor[4];
};

struct MoodPreset {
    float lightDir[3];
    float sunColor[3];
    float ambient[3];
    float absorb[3];
    float scatter[3];
    float skyZenith[3];
    float skyHorizon[3];
    float canopyDark[3];
    float canopyLit[3];
    float causticStrength;
    float specStrength;
    float petalTint[3];
};

MoodPreset GetMoodPreset(int moodIdx) {
    MoodPreset m{};
    switch (moodIdx) {
    case 1: // Golden
        m = {
            {0.68f, 0.38f, 0.62f},
            {1.45f, 0.84f, 0.44f},
            {0.18f, 0.16f, 0.22f},
            {0.64f, 0.42f, 0.48f},
            {0.042f, 0.072f, 0.088f},
            {0.18f, 0.21f, 0.40f},
            {1.05f, 0.54f, 0.26f},
            {0.04f, 0.05f, 0.03f},
            {0.24f, 0.14f, 0.06f},
            0.46f, 1.05f,
            {0.86f, 0.24f, 0.10f}
        };
        break;
    case 2: // Moonlit
        m = {
            {-0.38f, 0.52f, 0.76f},
            {0.78f, 0.94f, 1.24f},
            {0.065f, 0.105f, 0.185f},
            {1.05f, 0.52f, 0.30f},
            {0.008f, 0.025f, 0.062f},
            {0.015f, 0.04f, 0.11f},
            {0.09f, 0.17f, 0.30f},
            {0.01f, 0.02f, 0.03f},
            {0.04f, 0.08f, 0.11f},
            0.38f, 0.98f,
            {0.92f, 0.88f, 0.94f}
        };
        break;
    case 0: // Sunlit
    default:
        m = {
            {0.44f, 0.54f, 0.72f},
            {1.32f, 1.24f, 1.08f},
            {0.22f, 0.30f, 0.31f},
            {0.76f, 0.34f, 0.32f},
            {0.028f, 0.115f, 0.110f},
            {0.24f, 0.50f, 0.74f},
            {0.74f, 0.88f, 0.94f},
            {0.04f, 0.11f, 0.045f},
            {0.16f, 0.29f, 0.10f},
            0.52f, 0.88f,
            {0.99f, 0.84f, 0.87f}
        };
        break;
    }
    Norm3(m.lightDir[0], m.lightDir[1], m.lightDir[2]);
    return m;
}

inline float WrapAngle(float a) {
    while (a > kPi) a -= kTwoPi;
    while (a < -kPi) a += kTwoPi;
    return a;
}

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

struct BedVertex   { float pos[3]; float norm[3]; float col[3]; float mat[2]; };
struct KoiVertex   { float pos[3]; float norm[3]; float meta[4]; };
struct WaterVertex { float pos[3]; };
struct PadVertex   { float pos[3]; float norm[3]; float uv[2]; };
struct PropVertex  { float pos[3]; float norm[3]; float col[3]; float meta[4]; };

struct KoiEntity {
    int patternType = 0;
    float base[3]{};
    float patch[3]{};
    float accent[3]{};
    float fin[3]{};
    float scale = 1.0f;
    float baseDepth = -0.35f;
    float baseSpeed = 0.7f;
    float seed = 1.0f;

    float x = 0.0f, y = 0.0f, z = -0.35f;
    float targetZ = -0.35f;
    float heading = 0.0f;
    float curSpeed = 0.7f;
    float turnBend = 0.0f;
    float pitch = 0.0f;
    float swimPhase = 0.0f;
    float wanderAng = 0.0f;
    float wanderTimer = 1.0f;
    float burst = 0.0f;
    float wakeTimer = 0.0f;
};

struct LilyPadEntity {
    float x = 0.0f, y = 0.0f, z = 0.055f;
    float vx = 0.0f, vy = 0.0f;
    float radius = 0.48f;
    float rot = 0.0f, vrot = 0.0f;
    float tint = 0.3f;
    bool hasLotus = false;
    float lotusScale = 0.76f;
    float phase = 0.0f;
    float tiltX = 0.0f, tiltY = 0.0f;
    float rippleTimer = 0.0f;
};

struct FoodPellet {
    float x = 0.0f, y = 0.0f;
    float vx = 0.0f, vy = 0.0f;
    float age = 0.0f;
    bool eaten = false;
};

struct PadScreenCircle {
    float u = 0.0f;
    float v = 0.0f;
    float rU = 0.0f;
    float rV = 0.0f;
    bool valid = false;
};

// =========================================================================
// Procedural Polyphonic Stone-Drop Splash Synth (runs inside WasapiAudioEngine)
// =========================================================================
struct SplashFastRng {
    uint64_t state;
    explicit SplashFastRng(uint64_t seed) : state(seed ? seed : 0x9E3779B97F4A7C15ULL) {}
    uint32_t NextU32() {
        uint64_t x = state;
        x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
        state = x;
        return static_cast<uint32_t>((x * 0x2545F4914F6CDD1DULL) >> 32);
    }
    float Next01() { return static_cast<float>(NextU32() >> 8) / 16777216.0f; }
    float NextSigned() { return Next01() * 2.0f - 1.0f; }
};

struct SecondaryDrop {
    float delaySec = 0.0f;
    float fStart = 1000.0f;
    float fEnd = 1750.0f;
    float decay = 48.0f;
    float gain = 0.14f;
    float panOffset = 0.0f;
    double phase = 0.0;
};

struct SplashVoice {
    bool active = false;
    double ageSec = 0.0;
    float gain = 1.0f;
    float panL = 0.707f;
    float panR = 0.707f;

    float thumpFreq = 115.0f;
    double thumpPhase = 0.0;
    float bpZ1 = 0.0f, bpZ2 = 0.0f;
    float washLP = 0.0f;

    float bubbleDelaySec = 0.015f;
    float bubbleF0 = 310.0f;
    float bubbleF1 = 790.0f;
    float bubbleSweepRate = 34.0f;
    float bubbleDecay = 23.0f;
    double bubblePhase = 0.0;

    int dropCount = 3;
    SecondaryDrop drops[3]{};

    SplashFastRng rng{1};

    void Start(float pan, float intensity, uint32_t seed) {
        active = true;
        ageSec = 0.0;
        gain = std::clamp(intensity, 0.35f, 1.35f);
        rng = SplashFastRng(static_cast<uint64_t>(seed) * 0xBF58476D1CE4E5B9ULL + 0x94D049BB133111EBULL);

        float p = std::clamp(pan, -0.75f, 0.75f);
        float ang = (p * 0.5f + 0.5f) * 1.57079632679f;
        panL = std::cos(ang);
        panR = std::sin(ang);

        float stoneSize = 0.80f + rng.Next01() * 0.44f;

        thumpFreq = (108.0f + rng.Next01() * 32.0f) / stoneSize;
        thumpPhase = 0.0;
        bpZ1 = bpZ2 = washLP = 0.0f;

        bubbleDelaySec = 0.011f + stoneSize * 0.006f + rng.Next01() * 0.004f;
        bubbleF0 = (265.0f + rng.Next01() * 70.0f) / stoneSize;
        bubbleF1 = bubbleF0 * (2.15f + rng.Next01() * 0.55f);
        bubbleSweepRate = 28.0f + rng.Next01() * 14.0f;
        bubbleDecay = 19.0f + rng.Next01() * 8.0f;
        bubblePhase = 0.0;

        dropCount = 2 + (rng.Next01() > 0.38f ? 1 : 0);
        float tBase = 0.068f + rng.Next01() * 0.028f;
        for (int i = 0; i < dropCount; ++i) {
            auto& d = drops[i];
            d.delaySec = tBase + i * (0.042f + rng.Next01() * 0.036f);
            d.fStart = (780.0f + i * 240.0f + rng.Next01() * 260.0f) / (0.75f + 0.25f * stoneSize);
            d.fEnd = d.fStart * (1.42f + rng.Next01() * 0.32f);
            d.decay = 42.0f + rng.Next01() * 20.0f;
            d.gain = (0.17f - i * 0.035f) * (0.75f + rng.Next01() * 0.45f);
            d.panOffset = rng.NextSigned() * 0.28f;
            d.phase = 0.0;
        }
    }

    void RenderSample(float sampleRate, float& outL, float& outR) {
        if (!active) return;

        const float dt = 1.0f / sampleRate;
        const float t = static_cast<float>(ageSec);
        if (t > 0.62f) {
            active = false;
            return;
        }

        float white = rng.NextSigned();

        thumpPhase += 6.283185307179586 * thumpFreq * dt;
        float thumpEnv = (1.0f - std::exp(-t * 600.0f)) * std::exp(-t * 72.0f);
        float thump = static_cast<float>(std::sin(thumpPhase)) * thumpEnv * 0.26f;

        float fNorm = std::clamp(1350.0f / sampleRate, 0.005f, 0.35f);
        float fCut = 2.0f * std::sin(kPi * fNorm);
        float qDamp = 0.68f;
        float hp = white - bpZ2 - qDamp * bpZ1;
        bpZ1 += fCut * hp;
        bpZ2 += fCut * bpZ1;
        float slapEnv = (1.0f - std::exp(-t * 450.0f)) * std::exp(-t * 44.0f);
        float slap = bpZ1 * slapEnv * 0.34f;

        float bubble = 0.0f;
        if (t >= bubbleDelaySec) {
            float tau = t - bubbleDelaySec;
            float instFreq = bubbleF0 + (bubbleF1 - bubbleF0) * (1.0f - std::exp(-tau * bubbleSweepRate));
            bubblePhase += 6.283185307179586 * instFreq * dt;
            float rise = std::min(1.0f, tau / 0.0045f);
            float env = rise * rise * std::exp(-tau * bubbleDecay);
            float s1 = static_cast<float>(std::sin(bubblePhase));
            float s2 = static_cast<float>(std::sin(bubblePhase * 2.0));
            bubble = (s1 + 0.11f * s2) * env * 0.54f;
        }

        float washAlpha = std::clamp(720.0f * kTwoPi / sampleRate, 0.005f, 0.45f);
        washLP += washAlpha * (white - washLP);
        float washEnv = (1.0f - std::exp(-t * 65.0f)) * std::exp(-t * 10.5f);
        float wash = washLP * washEnv * 0.13f;

        float monoMain = (thump + slap + bubble + wash) * gain;
        float sL = monoMain * panL;
        float sR = monoMain * panR;

        for (int i = 0; i < dropCount; ++i) {
            auto& d = drops[i];
            if (t >= d.delaySec) {
                float tau = t - d.delaySec;
                if (tau < 0.16f) {
                    float f = d.fStart + (d.fEnd - d.fStart) * (1.0f - std::exp(-tau * 48.0f));
                    d.phase += 6.283185307179586 * f * dt;
                    float rise = std::min(1.0f, tau / 0.0025f);
                    float env = rise * std::exp(-tau * d.decay);
                    float ds = static_cast<float>(std::sin(d.phase)) * env * d.gain * gain;
                    float dl = std::clamp(panL - d.panOffset * 0.35f, 0.15f, 1.0f);
                    float dr = std::clamp(panR + d.panOffset * 0.35f, 0.15f, 1.0f);
                    sL += ds * dl;
                    sR += ds * dr;
                }
            }
        }

        outL += sL;
        outR += sR;
        ageSec += dt;
    }
};

struct StoneSplashSynth {
    static constexpr int MAX_VOICES = 8;

    struct PendingTrigger {
        float pan = 0.0f;
        float intensity = 1.0f;
        uint32_t seed = 1;
    };

    std::mutex queueMutex;
    std::vector<PendingTrigger> pending;
    std::atomic<uint32_t> triggerSeq{1};
    SplashVoice voices[MAX_VOICES]{};
    int nextVoice = 0;

    void TriggerStoneDrop(float normX01, float intensity = 1.0f) {
        PendingTrigger trig{};
        trig.pan = std::clamp(normX01 * 2.0f - 1.0f, -0.75f, 0.75f);
        trig.intensity = std::clamp(intensity, 0.4f, 1.3f);
        trig.seed = triggerSeq.fetch_add(1, std::memory_order_relaxed) * 2654435761u ^ static_cast<uint32_t>(GetTickCount64());

        std::lock_guard<std::mutex> lock(queueMutex);
        if (pending.size() < 8) {
            pending.push_back(trig);
        }
    }

    void ClearPending() {
        std::lock_guard<std::mutex> lock(queueMutex);
        pending.clear();
    }

    void Fill(float* stereoOut, uint32_t frames, uint32_t sampleRate) {
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            for (const auto& trig : pending) {
                int slot = -1;
                for (int i = 0; i < MAX_VOICES; ++i) {
                    if (!voices[i].active) { slot = i; break; }
                }
                if (slot < 0) {
                    slot = nextVoice;
                    nextVoice = (nextVoice + 1) % MAX_VOICES;
                }
                voices[slot].Start(trig.pan, trig.intensity, trig.seed);
            }
            pending.clear();
        }

        bool anyActive = false;
        for (int i = 0; i < MAX_VOICES; ++i) {
            if (voices[i].active) { anyActive = true; break; }
        }
        if (!anyActive) return;

        const float srF = static_cast<float>(std::max<uint32_t>(8000, sampleRate));
        for (uint32_t f = 0; f < frames; ++f) {
            float sL = 0.0f, sR = 0.0f;
            for (int i = 0; i < MAX_VOICES; ++i) {
                if (voices[i].active) {
                    voices[i].RenderSample(srF, sL, sR);
                }
            }
            stereoOut[f * 2 + 0] = std::tanh(sL * 0.95f);
            stereoOut[f * 2 + 1] = std::tanh(sR * 0.95f);
        }
    }
};

// =========================================================================
// KoiPondScene Plugin Implementation
// =========================================================================
class KoiPondScene final : public IWallpaperScene {
public:
    KoiPondScene() { BuildDescriptor(); }
    ~KoiPondScene() override { Shutdown(); }

    const SceneDescriptor& Descriptor() const override { return m_desc; }

    bool Init(const SceneInitContext& ctx, const SceneParams& initialParams) override {
        Shutdown();
        auto t0 = std::chrono::steady_clock::now();

        m_device = ctx.device;
        m_context = ctx.context;
        m_width = std::max<uint32_t>(1, ctx.width);
        m_height = std::max<uint32_t>(1, ctx.height);
        m_renderScale = std::clamp(ctx.renderScale, 0.25f, 1.0f);
        m_shaderDir = ctx.shaderDir;
        m_soundForceOff = ctx.soundForceOff;
        m_rngState = 13379u;
        m_simTime = 0.0f;
        m_waveAccum = 0.0f;
        m_rainAccum = 0.0f;
        m_previewSplashFeed = false;
        m_benchGpu = false;
        m_bedCacheDirty = true;
        m_cachedBedW = 0;
        m_cachedBedH = 0;
        m_cachedBedFloorStyle = -1;
        m_cachedBedMood = -1;

        ReadParams(initialParams);

        if (!CreateStatesAndBuffers()) return false;
        if (!CreateOffscreenTargets()) return false;
        if (!LoadShaders(false)) return false;
        if (!BuildSceneMeshes()) return false;
        InitSimulationEntities();
        RefreshCameraAndPadCircles(m_width, m_height);

        m_audio.Start([this](float* buf, uint32_t frames, uint32_t sr) {
            m_synth.Fill(buf, frames, sr);
        });
        ApplyParams(initialParams, false);

        auto t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        wchar_t logBuf[160]{};
        swprintf_s(logBuf, L"KoiPondScene::Init total=%.1fms (%ux%u)", ms, m_width, m_height);
        Logger::Info(logBuf);
        return true;
    }

    bool Resize(uint32_t width, uint32_t height, float /*taskbarBottomFrac*/, float /*taskbarOffsetNdc*/) override {
        if (width == 0 || height == 0) return true;
        bool sizeChanged = (width != m_width || height != m_height);
        m_width = width;
        m_height = height;
        if (!sizeChanged) return true;
        if (!CreateOffscreenTargets()) return false;
        RefreshCameraAndPadCircles(m_width, m_height);
        return true;
    }

    bool ReloadShaders() override {
        return LoadShaders(true);
    }

    void ApplyParams(const SceneParams& params, bool audioSystemPaused) override {
        bool prevSound = m_soundEnabled;
        ReadParams(params);
        m_audio.SetVolume(m_soundVolume);
        m_audio.SetSystemPaused(audioSystemPaused);
        m_audio.SetEnabled(!m_soundForceOff && m_soundEnabled);
        if (!m_soundForceOff && m_soundEnabled && !prevSound && !audioSystemPaused) {
            m_synth.TriggerStoneDrop(0.5f, 0.85f);
        }
        RefreshCameraAndPadCircles(m_width, m_height);
    }

    void OnReset(SceneParams& params) override {
        params = MakeDefaultParams(m_desc);
        ReadParams(params);
        ResetLilyPads();
        RefreshCameraAndPadCircles(m_width, m_height);
    }

    void SetAudioSystemPaused(bool paused) override {
        m_audio.SetSystemPaused(paused);
    }

    bool IsAudioAutoMuted() const override {
        return m_audio.IsAutoMuted();
    }

    bool WantsHover() const override {
        return m_hoverRipples.load(std::memory_order_relaxed);
    }

    bool HitTestSwallowDrag(float u, float v, int /*screenW*/, int /*screenH*/) const override {
        return HitTestPadScreen(u, v) >= 0;
    }

    void OnDesktopInput(const DesktopInputEvent& ev, SceneParams& /*params*/, bool& /*outParamsDirty*/) override {
        if (ev.type == DesktopInputType::DragStart) {
            int padIdx = HitTestPadScreen(ev.u, ev.v);
            if (padIdx >= 0) BeginPadDrag(padIdx, ev.u, ev.v);
        } else if (ev.type == DesktopInputType::DragMove) {
            UpdatePadDrag(ev.u, ev.v);
        } else if (ev.type == DesktopInputType::DragEnd) {
            EndPadDrag(ev.u, ev.v);
        } else if (ev.type == DesktopInputType::Click) {
            OnPointerClick(ev.u, ev.v);
            if (m_audio.IsEnabled()) m_synth.TriggerStoneDrop(ev.u, 1.0f);
        } else if (ev.type == DesktopInputType::DoubleClick) {
            FeedKoiAt(ev.u, ev.v);
            if (m_audio.IsEnabled()) m_synth.TriggerStoneDrop(ev.u, 0.58f);
        } else if (ev.type == DesktopInputType::HoverMove) {
            if (m_hoverRipples.load(std::memory_order_relaxed)) {
                OnPointerMove(ev.u, ev.v);
            }
        }
    }

    void HandlePreviewArgs(const std::vector<std::wstring>& args, SceneParams& params) override {
        for (const auto& raw : args) {
            std::wstring a = raw;
            std::transform(a.begin(), a.end(), a.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (a.rfind(L"--mood=", 0) == 0) {
                std::wstring v = a.substr(7);
                if (v == L"sunlit")       params.Set("LightingMood", 0.0f);
                else if (v == L"golden")  params.Set("LightingMood", 1.0f);
                else if (v == L"moonlit") params.Set("LightingMood", 2.0f);
            } else if (a.rfind(L"--floor=", 0) == 0) {
                std::wstring v = a.substr(8);
                if (v == L"sand")         params.Set("FloorStyle", 0.0f);
                else if (v == L"pebbles") params.Set("FloorStyle", 1.0f);
            } else if (a.rfind(L"--fish=", 0) == 0) {
                params.Set("FishDensity", Clamp01(static_cast<float>(_wtof(a.substr(7).c_str()))));
            } else if (a.rfind(L"--pads=", 0) == 0) {
                params.Set("LilyPadDensity", Clamp01(static_cast<float>(_wtof(a.substr(7).c_str()))));
            } else if (a.rfind(L"--rain=", 0) == 0) {
                params.Set("RainIntensity", Clamp01(static_cast<float>(_wtof(a.substr(7).c_str()))));
            } else if (a == L"--splash" || a == L"--feed") {
                m_previewSplashFeed = true;
            } else if (a == L"--bench-gpu") {
                m_benchGpu = true;
            }
        }
    }

    void StepSimulation(float dtSec) override {
        float dt = std::clamp(dtSec, 0.001f, 0.05f);
        m_simTime += dt;
        UpdateSimulation(dt, m_simTime);
        if (m_previewSplashFeed && m_simTime >= 2.2f) {
            m_previewSplashFeed = false;
            FeedKoiAt(0.5f, 0.5f);
            AddRipple(-0.35f, 0.15f, 6.0f, 1.05f);
        }
    }

    void UpdateAndRender(ID3D11RenderTargetView* backBufferRtv,
                         uint32_t outW, uint32_t outH,
                         float dtSec, float /*elapsedSec*/) override {
        if (!m_context || !backBufferRtv || !m_vsBed) return;
        StepSimulation(dtSec);
        if (m_benchGpu) {
            m_benchGpu = false;
            RunGpuTimestampBenchmark(backBufferRtv, outW, outH, m_simTime);
        }
        RenderScenePasses(backBufferRtv, outW, outH, m_simTime);
    }

    void Shutdown() override {
        m_audio.Shutdown();
        m_synth.ClearPending();
        m_pelletMesh.Reset();
        m_lotusMesh.Reset();
        m_padMesh.Reset();
        m_waterMesh.Reset();
        m_koiMesh.Reset();
        m_bouldersMesh.Reset();
        m_bedFloorMesh.Reset();
        m_samplerLinear.Reset();
        m_bsAlpha.Reset();
        m_dssNoDepth.Reset();
        m_dssDefault.Reset();
        m_rsNoCull.Reset();
        m_cbObject.Reset();
        m_cbFrame.Reset();
        m_ilProp.Reset(); m_ilPad.Reset(); m_ilWater.Reset(); m_ilKoi.Reset(); m_ilBed.Reset();
        m_psBedDyn.Reset(); m_psDofBlur.Reset(); m_psProp.Reset(); m_psPad.Reset(); m_psWater.Reset(); m_psKoi.Reset(); m_psBed.Reset();
        m_vsBedDyn.Reset(); m_vsDofBlur.Reset(); m_vsProp.Reset(); m_vsPad.Reset(); m_vsWater.Reset(); m_vsKoi.Reset(); m_vsBed.Reset();
        m_rippleSrv.Reset(); m_rippleTex.Reset();
        m_mainDepthSrv.Reset(); m_mainDsv.Reset(); m_mainDepthTex.Reset();
        m_underwaterDepthSrv.Reset(); m_underwaterDsv.Reset(); m_underwaterDepthTex.Reset();
        m_underwaterSrv.Reset(); m_underwaterRtv.Reset(); m_underwaterTex.Reset();
        m_bedCacheSrv.Reset(); m_bedCacheRtv.Reset(); m_bedCacheTex.Reset();
        m_bedBlurHSrv.Reset(); m_bedBlurHRtv.Reset(); m_bedBlurHTex.Reset();
        m_bedRawSrv.Reset(); m_bedRawRtv.Reset(); m_bedRawTex.Reset();
        m_bedCacheDirty = true;
        m_device = nullptr;
        m_context = nullptr;
    }

private:
    void BuildDescriptor() {
        m_desc.id = SceneId::KoiPond;
        m_desc.key = "koi_pond";
        m_desc.shortLabel = L"Koi Pond";
        m_desc.displayName = L"Koi Pond";
        m_desc.interactionHint = L"Click: splash • Double-click: feed koi • Drag lily pads";

        m_desc.controls = {
            ControlSpec::MakePillGroup("LightingMood", L"", 0, {
                {L"Sunlit",  true, 0.98f, 0.86f, 0.44f},
                {L"Golden",  true, 0.98f, 0.56f, 0.24f},
                {L"Moonlit", true, 0.58f, 0.78f, 1.00f},
            }, 0),
            ControlSpec::MakePillGroup("FloorStyle", L"", 0, {
                {L"River Sand",   true, 0.82f, 0.74f, 0.58f},
                {L"Dark Pebbles", true, 0.36f, 0.42f, 0.44f},
            }, 0),
            ControlSpec::MakeSlider("FishDensity", L"Fish Density", 0.47f, false, 0, "",
                [](float v, const SceneParams&) -> std::wstring {
                    wchar_t b[24]{};
                    swprintf_s(b, L"%d koi", FishDensityToCount(v));
                    return b;
                }),
            ControlSpec::MakeSlider("LilyPadDensity", L"Lily Pad Density", 0.50f, false, 0, "",
                [](float v, const SceneParams&) -> std::wstring {
                    int cnt = LilyPadDensityToCount(v);
                    if (cnt == 0) return L"None";
                    if (cnt == 1) return L"1 pad";
                    wchar_t b[24]{};
                    swprintf_s(b, L"%d pads", cnt);
                    return b;
                }),
            ControlSpec::MakeSlider("RainIntensity", L"Rain Intensity", 0.0f, false, 0, "",
                [](float v, const SceneParams&) -> std::wstring {
                    if (v < 0.02f) return L"Off";
                    wchar_t b[16]{};
                    swprintf_s(b, L"%d%%", static_cast<int>(std::lround(v * 100.0f)));
                    return b;
                }),
            ControlSpec::MakeToggle("HoverRipples", L"Hover Ripples", false,
                L"On • moving cursor trails water ripples",
                L"Off • ripples on click & pad drag only",
                L"", 1, false),
            ControlSpec::MakeToggle("SplashSound", L"Stone Splash Sound", false,
                L"On • stone-in-water plop on direct clicks",
                L"Off • silent ripples only",
                L"Auto-muted while other apps play audio",
                1, true),
            ControlSpec::MakeSlider("SplashVolume", L"Splash Volume", 0.60f, false, 1, "SplashSound"),
        };
    }

    void ReadParams(const SceneParams& p) {
        int nextMood       = std::clamp(p.GetInt("LightingMood", 0), 0, 2);
        int nextFloorStyle = std::clamp(p.GetInt("FloorStyle", 0), 0, 1);
        if (nextMood != m_mood || nextFloorStyle != m_floorStyle) {
            m_bedCacheDirty = true;
        }
        m_mood           = nextMood;
        m_floorStyle     = nextFloorStyle;
        m_fishDensity    = Clamp01(p.Get("FishDensity", 0.47f));
        m_lilyPadDensity = Clamp01(p.Get("LilyPadDensity", 0.50f));
        m_rainIntensity  = Clamp01(p.Get("RainIntensity", 0.0f));
        m_hoverRipples.store(p.GetBool("HoverRipples", false), std::memory_order_relaxed);
        m_soundEnabled   = p.GetBool("SplashSound", false);
        m_soundVolume    = Clamp01(p.Get("SplashVolume", 0.60f));
    }

    bool CreateStatesAndBuffers() {
        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

        cbDesc.ByteWidth = sizeof(FrameCBData);
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_cbFrame))) return false;
        cbDesc.ByteWidth = sizeof(ObjectCBData);
        if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_cbObject))) return false;

        D3D11_RASTERIZER_DESC rsDesc{};
        rsDesc.FillMode = D3D11_FILL_SOLID;
        rsDesc.CullMode = D3D11_CULL_NONE;
        rsDesc.DepthClipEnable = TRUE;
        if (FAILED(m_device->CreateRasterizerState(&rsDesc, &m_rsNoCull))) return false;

        D3D11_DEPTH_STENCIL_DESC dsDesc{};
        dsDesc.DepthEnable = TRUE;
        dsDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dsDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(m_device->CreateDepthStencilState(&dsDesc, &m_dssDefault))) return false;

        D3D11_DEPTH_STENCIL_DESC dsOffDesc{};
        dsOffDesc.DepthEnable = FALSE;
        dsOffDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        if (FAILED(m_device->CreateDepthStencilState(&dsOffDesc, &m_dssNoDepth))) return false;

        D3D11_BLEND_DESC bsDesc{};
        bsDesc.RenderTarget[0].BlendEnable = TRUE;
        bsDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bsDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bsDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bsDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bsDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bsDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bsDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(m_device->CreateBlendState(&bsDesc, &m_bsAlpha))) return false;

        D3D11_SAMPLER_DESC sampDesc{};
        sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(m_device->CreateSamplerState(&sampDesc, &m_samplerLinear))) return false;

        m_wavePrev.assign(SIM_W * SIM_H, 0.0f);
        m_waveCurr.assign(SIM_W * SIM_H, 0.0f);
        m_waveNext.assign(SIM_W * SIM_H, 0.0f);
        m_waveUpload.assign(SIM_W * SIM_H * 4, 0.0f);

        D3D11_TEXTURE2D_DESC rDesc{};
        rDesc.Width = SIM_W;
        rDesc.Height = SIM_H;
        rDesc.MipLevels = 1;
        rDesc.ArraySize = 1;
        rDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        rDesc.SampleDesc.Count = 1;
        rDesc.Usage = D3D11_USAGE_DYNAMIC;
        rDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        rDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(m_device->CreateTexture2D(&rDesc, nullptr, &m_rippleTex))) return false;
        if (FAILED(m_device->CreateShaderResourceView(m_rippleTex.Get(), nullptr, &m_rippleSrv))) return false;
        return true;
    }

    bool CreateOffscreenTargets() {
        m_sceneWidth  = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_width * m_renderScale)));
        m_sceneHeight = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(m_height * m_renderScale)));

        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_bedRawTex, m_bedRawRtv, m_bedRawSrv)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_bedBlurHTex, m_bedBlurHRtv, m_bedBlurHSrv)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_bedCacheTex, m_bedCacheRtv, m_bedCacheSrv)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_underwaterTex, m_underwaterRtv, m_underwaterSrv)) return false;
        if (!CreateDepthTarget(m_device, m_sceneWidth, m_sceneHeight, m_underwaterDepthTex, m_underwaterDsv, m_underwaterDepthSrv)) return false;
        if (!CreateDepthTarget(m_device, m_width, m_height, m_mainDepthTex, m_mainDsv, m_mainDepthSrv)) return false;
        m_bedCacheDirty = true;
        return true;
    }

    bool LoadShaders(bool forceLiveRecompile) {
        auto p = [&](const wchar_t* name) { return m_shaderDir + L"\\" + name; };
        constexpr int kCommon = IDR_KOI_HLSL_COMMON;

        ShaderBytes bVs, kVs, wVs, pVs, prVs;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_VS_BED,   p(L"bed.hlsl"),      IDR_KOI_HLSL_BED,      kCommon, "bed.hlsl",      "VSMain",    m_vsBed,   &bVs))  return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_PS_BED,   p(L"bed.hlsl"),      IDR_KOI_HLSL_BED,      kCommon, "bed.hlsl",      "PSMain",    m_psBed))         return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_VS_KOI,   p(L"koi.hlsl"),      IDR_KOI_HLSL_KOI,      kCommon, "koi.hlsl",      "VSMain",    m_vsKoi,   &kVs))  return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_PS_KOI,   p(L"koi.hlsl"),      IDR_KOI_HLSL_KOI,      kCommon, "koi.hlsl",      "PSMain",    m_psKoi))         return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_VS_WATER, p(L"water.hlsl"),    IDR_KOI_HLSL_WATER,    kCommon, "water.hlsl",    "VSMain",    m_vsWater, &wVs))  return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_PS_WATER, p(L"water.hlsl"),    IDR_KOI_HLSL_WATER,    kCommon, "water.hlsl",    "PSMain",    m_psWater))       return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_VS_PAD,   p(L"flora.hlsl"),    IDR_KOI_HLSL_FLORA,    kCommon, "flora.hlsl",    "VSLilyPad", m_vsPad,   &pVs))  return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_PS_PAD,   p(L"flora.hlsl"),    IDR_KOI_HLSL_FLORA,    kCommon, "flora.hlsl",    "PSLilyPad", m_psPad))         return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_VS_PROP,  p(L"flora.hlsl"),    IDR_KOI_HLSL_FLORA,    kCommon, "flora.hlsl",    "VSProp",    m_vsProp,  &prVs)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_PS_PROP,  p(L"flora.hlsl"),    IDR_KOI_HLSL_FLORA,    kCommon, "flora.hlsl",    "PSProp",    m_psProp))        return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_VS_DOF,     p(L"dof_blur.hlsl"),    IDR_KOI_HLSL_DOF_BLUR, kCommon, "dof_blur.hlsl",    "VSMain", m_vsDofBlur)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_PS_DOF,     p(L"dof_blur.hlsl"),    IDR_KOI_HLSL_DOF_BLUR, kCommon, "dof_blur.hlsl",    "PSMain", m_psDofBlur)) return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_VS_BED_DYN, p(L"bed_dynamic.hlsl"), IDR_KOI_HLSL_BED_DYN,  kCommon, "bed_dynamic.hlsl", "VSMain", m_vsBedDyn))  return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_KOI_CSO_PS_BED_DYN, p(L"bed_dynamic.hlsl"), IDR_KOI_HLSL_BED_DYN,  kCommon, "bed_dynamic.hlsl", "PSMain", m_psBedDyn))  return false;
        m_bedCacheDirty = true;

        const D3D11_INPUT_ELEMENT_DESC bedElem[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        const D3D11_INPUT_ELEMENT_DESC koiElem[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        const D3D11_INPUT_ELEMENT_DESC waterElem[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        const D3D11_INPUT_ELEMENT_DESC padElem[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        const D3D11_INPUT_ELEMENT_DESC propElem[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };

        if (FAILED(m_device->CreateInputLayout(bedElem,   _countof(bedElem),   bVs.ptr,  bVs.size,  &m_ilBed)))   return false;
        if (FAILED(m_device->CreateInputLayout(koiElem,   _countof(koiElem),   kVs.ptr,  kVs.size,  &m_ilKoi)))   return false;
        if (FAILED(m_device->CreateInputLayout(waterElem, _countof(waterElem), wVs.ptr,  wVs.size,  &m_ilWater))) return false;
        if (FAILED(m_device->CreateInputLayout(padElem,   _countof(padElem),   pVs.ptr,  pVs.size,  &m_ilPad)))   return false;
        if (FAILED(m_device->CreateInputLayout(propElem,  _countof(propElem),  prVs.ptr, prVs.size, &m_ilProp)))  return false;
        return true;
    }

    bool BuildSceneMeshes() {
        // 1. Riverbed floor mesh + 3D dark basalt/slate/jade river boulders
        {
            std::vector<BedVertex> floorVerts;
            std::vector<uint32_t> floorIdx;
            const int gx = 48, gy = 32;
            const float baseZ = -1.52f;
            for (int j = 0; j <= gy; ++j) {
                float y = (static_cast<float>(j) / gy * 2.0f - 1.0f) * POND_HALF_Y;
                for (int i = 0; i <= gx; ++i) {
                    float x = (static_cast<float>(i) / gx * 2.0f - 1.0f) * POND_HALF_X;
                    float edgeDist = std::hypot(x / POND_HALF_X, y / POND_HALF_Y);
                    float bowl = std::min(0.45f, std::pow(edgeDist, 2.1f) * 0.36f);
                    float undul = 0.055f * std::sin(x * 1.15f) * std::cos(y * 1.25f) + 0.025f * std::sin(x * 2.6f + y * 2.1f);
                    float z = baseZ + bowl + undul;
                    float nx = -0.06f * std::cos(x * 1.15f), ny = -0.06f * std::sin(y * 1.25f), nz = 1.0f;
                    Norm3(nx, ny, nz);
                    float tone = 0.16f + 0.03f * std::sin(x * 1.5f + y * 1.9f);
                    floorVerts.push_back({{x, y, z}, {nx, ny, nz}, {tone * 0.94f, tone * 0.92f, tone * 0.84f}, {0.0f, 0.0f}});
                }
            }
            for (int j = 0; j < gy; ++j) {
                for (int i = 0; i < gx; ++i) {
                    uint32_t a = j * (gx + 1) + i, b = a + 1, c = a + (gx + 1), d = c + 1;
                    floorIdx.insert(floorIdx.end(), {a, b, d, a, d, c});
                }
            }
            if (!UploadGpuMesh(m_device, floorVerts, floorIdx, m_bedFloorMesh)) return false;

            Mulberry32 rand(7731);
            std::vector<BedVertex> verts;
            std::vector<uint32_t> idx;
            const float palettes[6][3] = {
                {0.115f, 0.132f, 0.138f}, {0.155f, 0.168f, 0.165f}, {0.105f, 0.125f, 0.122f},
                {0.125f, 0.158f, 0.135f}, {0.175f, 0.165f, 0.148f}, {0.135f, 0.152f, 0.158f}
            };
            struct StoneRec { float x, y, r; };
            std::vector<StoneRec> placed;

            for (int s = 0; s < 220; ++s) {
                float rx = (rand.Next() * 2.0f - 1.0f) * (POND_HALF_X - 0.7f);
                float ry = (rand.Next() * 2.0f - 1.0f) * (POND_HALF_Y - 0.6f);
                bool isBoulder = (s < 28);
                bool isMed = (s >= 28 && s < 120);
                float rad = isBoulder ? (0.34f + rand.Next() * 0.42f) : (isMed ? (0.15f + rand.Next() * 0.19f) : (0.08f + rand.Next() * 0.10f));

                bool overlap = false;
                for (const auto& p : placed) {
                    if (std::hypot(rx - p.x, ry - p.y) < (rad + p.r) * (isBoulder ? 0.85f : 0.72f)) { overlap = true; break; }
                }
                if (overlap) continue;

                float edgeDist = std::hypot(rx / POND_HALF_X, ry / POND_HALF_Y);
                float floorZ = baseZ + std::min(0.45f, std::pow(edgeDist, 2.1f) * 0.36f)
                             + 0.055f * std::sin(rx * 1.15f) * std::cos(ry * 1.25f);
                float sx = rad * (0.82f + rand.Next() * 0.56f);
                float sy = rad * (0.68f + rand.Next() * 0.44f);
                float sz = rad * (0.28f + rand.Next() * 0.32f);
                float ang = rand.Next() * kTwoPi;
                float ca = std::cos(ang), sa = std::sin(ang);
                const float* pal = palettes[static_cast<int>(rand.Next() * 6.0f) % 6];
                float shade = 0.86f + rand.Next() * 0.28f;
                float p1 = rand.Next() * kTwoPi, p2 = rand.Next() * kTwoPi, p3 = rand.Next() * kTwoPi;
                float rockSeed = rand.Next() * 50.0f;
                bool hasMoss = isBoulder && (rand.Next() > 0.45f);
                placed.push_back({rx, ry, rad});

                int stacks = isBoulder ? 18 : (isMed ? 12 : 8);
                int slices = isBoulder ? 32 : (isMed ? 20 : 14);
                uint32_t vStart = static_cast<uint32_t>(verts.size());

                for (int st = 0; st <= stacks; ++st) {
                    float phi = (static_cast<float>(st) / stacks) * kPi * 0.76f;
                    float sp = std::sin(phi), cp = std::cos(phi);
                    for (int sl = 0; sl <= slices; ++sl) {
                        float th = (static_cast<float>(sl) / slices) * kTwoPi;
                        float ct = std::cos(th), stt = std::sin(th);
                        float wob = 1.0f + 0.12f * std::sin(th * 2.0f + p1) * sp
                                         + 0.07f * std::cos(th * 3.0f + p2) * sp
                                         + 0.035f * std::sin(th * 5.0f + p3) * sp;
                        float lx = sp * ct * sx * wob;
                        float ly = sp * stt * sy * wob;
                        float lz = cp * sz;
                        float wx = rx + lx * ca - ly * sa;
                        float wy = ry + lx * sa + ly * ca;
                        float wz = floorZ + lz - sz * 0.30f;

                        float nlx = sp * ct / sx, nly = sp * stt / sy, nlz = cp / sz;
                        Norm3(nlx, nly, nlz);
                        float nx = nlx * ca - nly * sa;
                        float ny = nlx * sa + nly * ca;
                        float nz = nlz;

                        float ao = 0.62f + 0.38f * std::pow(std::max(0.0f, cp), 0.7f);
                        float moss = (hasMoss && nz > 0.70f) ? (nz - 0.70f) * 0.55f : 0.0f;
                        float cr = (pal[0] * shade * (1.0f - moss) + 0.09f * moss) * ao;
                        float cg = (pal[1] * shade * (1.0f - moss) + 0.17f * moss) * ao;
                        float cb = (pal[2] * shade * (1.0f - moss) + 0.08f * moss) * ao;
                        verts.push_back({{wx, wy, wz}, {nx, ny, nz}, {cr, cg, cb}, {1.0f, rockSeed}});
                    }
                }
                for (int st = 0; st < stacks; ++st) {
                    for (int sl = 0; sl < slices; ++sl) {
                        uint32_t a = vStart + st * (slices + 1) + sl, b = a + 1, c = a + (slices + 1), d = c + 1;
                        idx.insert(idx.end(), {a, c, b, b, c, d});
                    }
                }
            }
            if (!UploadGpuMesh(m_device, verts, idx, m_bouldersMesh)) return false;
        }

        // 2. Sculpted 3D Nishikigoi Koi Mesh
        {
            std::vector<KoiVertex> verts;
            std::vector<uint32_t> idx;
            auto pushV = [&](float x, float y, float z, float nx, float ny, float nz, float s, float u, float partId, float finFrac) {
                Norm3(nx, ny, nz);
                verts.push_back({{x, y, z}, {nx, ny, nz}, {s, u, partId, finFrac}});
            };
            auto bodyRadius = [](float s, float& halfW, float& topZ, float& botZ) {
                float t = Clamp01(s / 0.74f);
                if (t < 0.27f) {
                    float ease = std::pow(std::sin((t / 0.27f) * kPi * 0.5f), 0.70f);
                    halfW = 0.014f + 0.148f * ease;
                    topZ  = 0.010f + 0.128f * ease;
                    botZ  = 0.010f + 0.114f * ease;
                } else {
                    float k = (t - 0.27f) / 0.73f;
                    halfW = 0.019f + 0.143f * std::pow(1.0f - k, 1.44f);
                    topZ  = 0.026f + 0.112f * std::pow(1.0f - k, 1.24f);
                    botZ  = 0.022f + 0.102f * std::pow(1.0f - k, 1.36f);
                }
            };

            const int segS = 32, segT = 24;
            for (int i = 0; i <= segS; ++i) {
                float s = (static_cast<float>(i) / segS) * 0.74f;
                float x = 0.50f - s * 1.04f;
                float halfW, topZ, botZ;
                bodyRadius(s, halfW, topZ, botZ);
                for (int j = 0; j <= segT; ++j) {
                    float u = static_cast<float>(j) / segT;
                    float th = u * kTwoPi;
                    float ct = std::cos(th), st = std::sin(th);
                    float backFull = 1.0f + 0.14f * std::max(0.0f, ct) * std::fabs(st);
                    float y = st * halfW * backFull;
                    float z = (ct >= 0.0f) ? ct * topZ : ct * botZ;
                    float nx = (s < 0.18f) ? (0.48f * (1.0f - s / 0.18f)) : -0.14f;
                    float ny = st / std::max(0.02f, halfW);
                    float nz = ct / std::max(0.02f, (ct >= 0.0f) ? topZ : botZ);
                    pushV(x, y, z, nx, ny, nz, s, u, 0.0f, 0.0f);
                }
            }
            for (int i = 0; i < segS; ++i) {
                for (int j = 0; j < segT; ++j) {
                    uint32_t a = i * (segT + 1) + j, b = a + 1, c = a + (segT + 1), d = c + 1;
                    idx.insert(idx.end(), {a, b, d, a, d, c});
                }
            }

            // Forked Caudal Tail Fin
            {
                const int tSegS = 12, tSegV = 14;
                uint32_t start = static_cast<uint32_t>(verts.size());
                for (int i = 0; i <= tSegS; ++i) {
                    float frac = static_cast<float>(i) / tSegS;
                    for (int j = 0; j <= tSegV; ++j) {
                        float v = (static_cast<float>(j) / tSegV) * 2.0f - 1.0f;
                        float forkNotch = 1.0f - 0.36f * std::exp(-v * v * 4.2f);
                        float s = 0.72f + frac * 0.32f * forkNotch;
                        float x = 0.50f - s * 1.04f;
                        float spreadZ = (0.030f + 0.172f * std::pow(frac, 0.84f)) * v;
                        float veilY = std::sin(v * kPi) * 0.040f * std::pow(frac, 1.15f);
                        pushV(x, veilY, spreadZ, -0.1f, 0.95f, 0.25f, s, v * 0.5f + 0.5f, 1.0f, frac);
                    }
                }
                for (int i = 0; i < tSegS; ++i) {
                    for (int j = 0; j < tSegV; ++j) {
                        uint32_t a = start + i * (tSegV + 1) + j, b = a + 1, c = a + (tSegV + 1), d = c + 1;
                        idx.insert(idx.end(), {a, b, d, a, d, c});
                    }
                }
            }

            auto addSideFin = [&](float side, float baseS, float baseY, float baseZ, float lenOut, float chord, float sweepBack, float droopZ, float partId) {
                const int fU = 9, fV = 8;
                uint32_t start = static_cast<uint32_t>(verts.size());
                float bx = 0.50f - baseS * 1.04f;
                for (int i = 0; i <= fU; ++i) {
                    float out = static_cast<float>(i) / fU;
                    float curChord = chord * (0.44f + 0.86f * std::pow(std::sin(out * kPi * 0.88f), 0.64f));
                    for (int j = 0; j <= fV; ++j) {
                        float ch = static_cast<float>(j) / fV;
                        float reach = out * lenOut * (0.72f + 0.28f * std::pow(std::sin(ch * kPi), 0.52f));
                        float x = bx - reach * sweepBack + (0.34f - ch) * curChord;
                        float y = side * (baseY + reach);
                        float z = baseZ - reach * droopZ + 0.014f * std::sin(out * kPi);
                        float sApprox = std::clamp((0.50f - x) / 1.04f, 0.1f, 0.85f);
                        pushV(x, y, z, 0.0f, side * 0.14f, 0.98f, sApprox, ch, partId, out);
                    }
                }
                for (int i = 0; i < fU; ++i) {
                    for (int j = 0; j < fV; ++j) {
                        uint32_t a = start + i * (fV + 1) + j, b = a + 1, c = a + (fV + 1), d = c + 1;
                        idx.insert(idx.end(), {a, b, d, a, d, c});
                    }
                }
            };
            addSideFin( 1.0f, 0.22f, 0.105f, -0.042f, 0.255f, 0.162f, 0.50f, 0.15f, 2.0f);
            addSideFin(-1.0f, 0.22f, 0.105f, -0.042f, 0.255f, 0.162f, 0.50f, 0.15f, 3.0f);
            addSideFin( 1.0f, 0.48f, 0.055f, -0.062f, 0.128f, 0.095f, 0.65f, 0.22f, 2.0f);
            addSideFin(-1.0f, 0.48f, 0.055f, -0.062f, 0.128f, 0.095f, 0.65f, 0.22f, 3.0f);

            // Dorsal Fin
            {
                const int dU = 14, dV = 6;
                uint32_t start = static_cast<uint32_t>(verts.size());
                for (int i = 0; i <= dU; ++i) {
                    float t = static_cast<float>(i) / dU;
                    float s = 0.26f + t * 0.37f;
                    float hw, tz, bz;
                    bodyRadius(s, hw, tz, bz);
                    float hMax = 0.12f * std::pow(std::sin(t * kPi * 0.92f + 0.15f), 0.70f);
                    for (int j = 0; j <= dV; ++j) {
                        float frac = static_cast<float>(j) / dV;
                        float x = 0.50f - (s + frac * 0.055f) * 1.04f;
                        float y = 0.008f * std::sin(t * kPi) * frac;
                        float z = tz - 0.012f + frac * hMax;
                        pushV(x, y, z, 0.0f, 0.95f, 0.3f, s, t, 4.0f, frac);
                    }
                }
                for (int i = 0; i < dU; ++i) {
                    for (int j = 0; j < dV; ++j) {
                        uint32_t a = start + i * (dV + 1) + j, b = a + 1, c = a + (dV + 1), d = c + 1;
                        idx.insert(idx.end(), {a, b, d, a, d, c});
                    }
                }
            }

            // Glossy 3D Eyes
            auto addEye = [&](float side) {
                const float cx = 0.402f, cy = side * 0.096f, cz = 0.028f, r = 0.024f;
                const int st = 7, sl = 12;
                uint32_t start = static_cast<uint32_t>(verts.size());
                for (int i = 0; i <= st; ++i) {
                    float phi = (static_cast<float>(i) / st) * kPi;
                    for (int j = 0; j <= sl; ++j) {
                        float th = (static_cast<float>(j) / sl) * kTwoPi;
                        float nx = std::sin(phi) * std::cos(th), ny = std::sin(phi) * std::sin(th), nz = std::cos(phi);
                        float irisDot = std::max(0.0f, ny * side * 0.85f + nz * 0.45f + nx * 0.25f);
                        pushV(cx + nx * r, cy + ny * r, cz + nz * r, nx, ny, nz, 0.09f, irisDot, 5.0f, 0.0f);
                    }
                }
                for (int i = 0; i < st; ++i) {
                    for (int j = 0; j < sl; ++j) {
                        uint32_t a = start + i * (sl + 1) + j, b = a + 1, c = a + (sl + 1), d = c + 1;
                        idx.insert(idx.end(), {a, c, b, b, c, d});
                    }
                }
            };
            addEye(1.0f); addEye(-1.0f);

            // Barbels
            auto addBarbel = [&](float side) {
                uint32_t start = static_cast<uint32_t>(verts.size());
                const float pts[3][3] = {{0.486f, side*0.036f, -0.022f}, {0.508f, side*0.066f, -0.033f}, {0.496f, side*0.092f, -0.044f}};
                for (int i = 0; i < 3; ++i) {
                    float f = static_cast<float>(i) * 0.5f, r = 0.006f * (1.0f - f * 0.65f);
                    pushV(pts[i][0], pts[i][1], pts[i][2] + r, 0.0f, side,  0.5f, 0.02f, 0.5f, 6.0f, f);
                    pushV(pts[i][0], pts[i][1], pts[i][2] - r, 0.0f, side, -0.5f, 0.02f, 0.5f, 6.0f, f);
                }
                for (int i = 0; i < 2; ++i) {
                    uint32_t a = start + i * 2;
                    idx.insert(idx.end(), {a, a+1, a+3, a, a+3, a+2});
                }
            };
            addBarbel(1.0f); addBarbel(-1.0f);

            if (!UploadGpuMesh(m_device, verts, idx, m_koiMesh)) return false;
        }

        // 3. Water Surface Plane
        {
            std::vector<WaterVertex> verts = {
                {{-POND_HALF_X, -POND_HALF_Y, 0.0f}},
                {{ POND_HALF_X, -POND_HALF_Y, 0.0f}},
                {{ POND_HALF_X,  POND_HALF_Y, 0.0f}},
                {{-POND_HALF_X,  POND_HALF_Y, 0.0f}},
            };
            std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
            if (!UploadGpuMesh(m_device, verts, idx, m_waterMesh)) return false;
        }

        // 4. Sculpted 3D Lily Pad
        {
            std::vector<PadVertex> verts;
            std::vector<uint32_t> idx;
            const int rings = 10, segs = 64;
            const float notchHalf = 0.17f;

            verts.push_back({{0.0f, 0.0f, -0.014f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}});
            for (int r = 1; r <= rings; ++r) {
                float rf = static_cast<float>(r) / rings;
                for (int s = 0; s <= segs; ++s) {
                    float frac = static_cast<float>(s) / segs;
                    float ang = notchHalf + frac * (kTwoPi - notchHalf * 2.0f);
                    float edgeFade = std::min(1.0f, std::min(frac, 1.0f - frac) * 14.0f);
                    float wob = (0.97f + 0.03f * edgeFade) * (1.0f + 0.036f * std::sin(ang * 3.0f + 0.4f)
                        + 0.022f * std::cos(ang * 5.0f + 1.3f) + 0.012f * std::sin(ang * 9.0f));
                    float rad = rf * wob;
                    float x = std::cos(ang) * rad, y = std::sin(ang) * rad;
                    float z = -0.014f * std::exp(-rf * rf * 16.0f) + std::pow(rf, 5.0f) * 0.048f
                            + 0.012f * std::sin(ang * 3.0f + 0.8f) * std::sin(rf * kPi);
                    float dZdr = 0.014f * 32.0f * rf * std::exp(-rf * rf * 16.0f) + 5.0f * std::pow(rf, 4.0f) * 0.048f;
                    float nx = -std::cos(ang) * dZdr, ny = -std::sin(ang) * dZdr, nz = 1.0f;
                    Norm3(nx, ny, nz);
                    verts.push_back({{x, y, z}, {nx, ny, nz}, {x, y}});
                }
            }
            uint32_t stride = segs + 1;
            for (int s = 0; s < segs; ++s) idx.insert(idx.end(), {0u, static_cast<uint32_t>(1 + s), static_cast<uint32_t>(2 + s)});
            for (int r = 1; r < rings; ++r) {
                uint32_t a0 = 1 + (r - 1) * stride, b0 = 1 + r * stride;
                for (int s = 0; s < segs; ++s) {
                    idx.insert(idx.end(), {a0 + s, b0 + s, b0 + s + 1, a0 + s, b0 + s + 1, a0 + s + 1});
                }
            }
            if (!UploadGpuMesh(m_device, verts, idx, m_padMesh)) return false;
        }

        // 5. 4-Whorl 3D Sacred Lotus Blossom
        {
            Mulberry32 rand(3141);
            std::vector<PropVertex> verts;
            std::vector<uint32_t> idx;
            auto pushV = [&](float x, float y, float z, float nx, float ny, float nz,
                             float r, float g, float b, float pt, float pv, float ao, float isSolid) {
                Norm3(nx, ny, nz);
                verts.push_back({{x, y, z}, {nx, ny, nz}, {r, g, b}, {pt, pv, ao, isSolid}});
            };
            auto addRing = [&](int count, float tiltRad, float len, float width, float baseZ, float rotOff, float tipPink, float ringAO) {
                const int pU = 10, pV = 6;
                for (int k = 0; k < count; ++k) {
                    float ang = rotOff + (static_cast<float>(k) / count) * kTwoPi + (rand.Next() - 0.5f) * 0.08f;
                    float tilt = tiltRad + (rand.Next() - 0.5f) * 0.09f;
                    float plen = len * (0.94f + rand.Next() * 0.12f);
                    float ca = std::cos(ang), sa = std::sin(ang);
                    uint32_t start = static_cast<uint32_t>(verts.size());
                    for (int i = 0; i <= pU; ++i) {
                        float t = static_cast<float>(i) / pU;
                        float profW = std::pow(std::sin(std::pow(t, 0.80f) * kPi), 0.54f) * width;
                        float rOut = 0.026f + std::sin(tilt) * plen * t + 0.025f * t * t;
                        float arch = std::cos(tilt) * plen * std::pow(t, 0.78f) + 0.095f * std::sin(t * kPi) - 0.018f * t * t * t;
                        for (int j = 0; j <= pV; ++j) {
                            float v = (static_cast<float>(j) / pV) * 2.0f - 1.0f;
                            float cup = (1.0f - v * v) * 0.048f * std::sin(t * kPi);
                            float lx = rOut, ly = v * profW, lz = baseZ + arch - cup;
                            float nlx = -std::cos(tilt) * 0.42f + t * 0.25f, nly = v * 0.55f, nlz = 0.88f;
                            Norm3(nlx, nly, nlz);
                            float ao = ringAO * (0.44f + 0.56f * Smoothstep(0.04f, 0.58f, t));
                            float blush = std::pow(t, 1.08f) * tipPink;
                            float warmHeart = (1.0f - Smoothstep(0.0f, 0.42f, t)) * 0.20f;
                            float r = 1.00f * (1.0f - blush) + 0.96f * blush;
                            float g = (0.96f + warmHeart * 0.02f) * (1.0f - blush) + 0.42f * blush;
                            float b = (0.86f - warmHeart * 0.30f) * (1.0f - blush) + 0.62f * blush;
                            pushV(lx * ca - ly * sa, lx * sa + ly * ca, lz,
                                  nlx * ca - nly * sa, nlx * sa + nly * ca, nlz, r, g, b, t, v, ao, 0.0f);
                        }
                    }
                    for (int i = 0; i < pU; ++i) {
                        for (int j = 0; j < pV; ++j) {
                            uint32_t a = start + i * (pV + 1) + j, b = a + 1, c = a + (pV + 1), d = c + 1;
                            idx.insert(idx.end(), {a, b, d, a, d, c});
                        }
                    }
                }
            };
            addRing(10, 1.18f, 0.36f, 0.112f, 0.008f, 0.00f, 0.88f, 0.86f);
            addRing(9,  0.86f, 0.32f, 0.104f, 0.024f, 0.32f, 0.78f, 0.92f);
            addRing(7,  0.54f, 0.27f, 0.090f, 0.040f, 0.15f, 0.62f, 0.96f);
            addRing(5,  0.28f, 0.21f, 0.072f, 0.052f, 0.52f, 0.44f, 1.00f);

            // Seed pod + golden stamens
            {
                const int st = 5, sl = 12;
                const float rad = 0.062f;
                uint32_t start = static_cast<uint32_t>(verts.size());
                for (int i = 0; i <= st; ++i) {
                    float phi = (static_cast<float>(i) / st) * kPi * 0.52f;
                    for (int j = 0; j <= sl; ++j) {
                        float th = (static_cast<float>(j) / sl) * kTwoPi;
                        float nx = std::sin(phi) * std::cos(th), ny = std::sin(phi) * std::sin(th), nz = std::cos(phi);
                        float flatTop = (nz > 0.78f) ? 0.82f : nz;
                        pushV(nx * rad, ny * rad, 0.048f + flatTop * 0.058f, nx, ny, nz, 0.84f, 0.74f, 0.22f, 0.5f, 0.0f, 0.92f, 1.0f);
                    }
                }
                for (int i = 0; i < st; ++i) {
                    for (int j = 0; j < sl; ++j) {
                        uint32_t a = start + i * (sl + 1) + j, b = a + 1, c = a + (sl + 1), d = c + 1;
                        idx.insert(idx.end(), {a, c, b, b, c, d});
                    }
                }
                for (int k = 0; k < 28; ++k) {
                    float ang = (static_cast<float>(k) / 28.0f) * kTwoPi + (rand.Next() - 0.5f) * 0.12f;
                    float ca = std::cos(ang), sa = std::sin(ang);
                    float r0 = 0.056f + rand.Next() * 0.014f, r1 = r0 + 0.036f + rand.Next() * 0.016f;
                    float h1 = 0.112f + rand.Next() * 0.022f, w = 0.008f;
                    uint32_t sIdx = static_cast<uint32_t>(verts.size());
                    pushV(ca*r0 - sa*w, sa*r0 + ca*w, 0.055f, ca, sa, 0.4f, 0.92f, 0.70f, 0.14f, 0.0f, 0.0f, 0.65f, 1.0f);
                    pushV(ca*r0 + sa*w, sa*r0 - ca*w, 0.055f, ca, sa, 0.4f, 0.92f, 0.70f, 0.14f, 0.0f, 0.0f, 0.65f, 1.0f);
                    pushV(ca*r1 - sa*w*0.8f, sa*r1 + ca*w*0.8f, h1, ca, sa, 0.7f, 1.00f, 0.84f, 0.22f, 1.0f, 0.0f, 1.0f, 1.0f);
                    pushV(ca*r1 + sa*w*0.8f, sa*r1 - ca*w*0.8f, h1, ca, sa, 0.7f, 1.00f, 0.84f, 0.22f, 1.0f, 0.0f, 1.0f, 1.0f);
                    idx.insert(idx.end(), {sIdx, sIdx+1, sIdx+3, sIdx, sIdx+3, sIdx+2});
                }
            }
            if (!UploadGpuMesh(m_device, verts, idx, m_lotusMesh)) return false;
        }

        // 6. Food Pellet sphere
        {
            std::vector<PropVertex> verts;
            std::vector<uint32_t> idx;
            const int st = 6, sl = 10;
            for (int i = 0; i <= st; ++i) {
                float phi = (static_cast<float>(i) / st) * kPi;
                for (int j = 0; j <= sl; ++j) {
                    float th = (static_cast<float>(j) / sl) * kTwoPi;
                    float nx = std::sin(phi) * std::cos(th), ny = std::sin(phi) * std::sin(th), nz = std::cos(phi);
                    float wob = 1.0f + 0.08f * std::sin(th * 2.0f) * std::sin(phi);
                    verts.push_back({{nx * 0.042f * wob, ny * 0.042f * wob, nz * 0.032f}, {nx, ny, nz}, {0.72f, 0.48f, 0.25f}, {0.5f, 0.0f, 0.92f, 1.0f}});
                }
            }
            for (int i = 0; i < st; ++i) {
                for (int j = 0; j < sl; ++j) {
                    uint32_t ia = i * (sl + 1) + j, ib = ia + 1, ic = ia + (sl + 1), id = ic + 1;
                    idx.insert(idx.end(), {ia, ic, ib, ib, ic, id});
                }
            }
            if (!UploadGpuMesh(m_device, verts, idx, m_pelletMesh)) return false;
        }

        return true;
    }

    void InitSimulationEntities() {
        m_kois.clear();
        m_pads.clear();
        m_pellets.clear();

        const KoiEntity templates[MAX_KOI] = {
            {0, {0.97f,0.96f,0.93f}, {0.92f,0.16f,0.04f}, {0.06f,0.06f,0.08f}, {0.97f,0.94f,0.88f}, 1.18f, -0.28f, 0.68f,  1.1f},
            {1, {0.96f,0.95f,0.92f}, {0.90f,0.15f,0.05f}, {0.05f,0.05f,0.07f}, {0.95f,0.93f,0.88f}, 1.08f, -0.46f, 0.64f,  2.7f},
            {3, {0.95f,0.72f,0.14f}, {1.00f,0.86f,0.34f}, {0.80f,0.50f,0.08f}, {0.98f,0.86f,0.42f}, 1.14f, -0.25f, 0.72f,  4.3f},
            {2, {0.06f,0.065f,0.08f},{0.92f,0.16f,0.05f}, {0.96f,0.95f,0.92f}, {0.88f,0.88f,0.86f}, 1.05f, -0.60f, 0.60f,  5.9f},
            {4, {0.98f,0.98f,0.96f}, {0.90f,0.10f,0.06f}, {0.95f,0.95f,0.94f}, {0.98f,0.98f,0.96f}, 1.02f, -0.38f, 0.74f,  7.4f},
            {0, {0.97f,0.94f,0.88f}, {0.95f,0.32f,0.04f}, {0.07f,0.07f,0.09f}, {0.97f,0.90f,0.78f}, 0.96f, -0.70f, 0.58f,  9.2f},
            {5, {0.92f,0.94f,0.97f}, {0.99f,0.96f,0.86f}, {0.78f,0.82f,0.86f}, {0.95f,0.97f,0.99f}, 0.98f, -0.52f, 0.70f, 11.5f},
            {1, {0.97f,0.96f,0.93f}, {0.94f,0.22f,0.05f}, {0.06f,0.06f,0.08f}, {0.96f,0.94f,0.89f}, 1.06f, -0.34f, 0.66f, 14.1f},
            {3, {0.96f,0.62f,0.12f}, {1.00f,0.82f,0.32f}, {0.76f,0.42f,0.08f}, {0.98f,0.82f,0.40f}, 0.92f, -0.64f, 0.62f, 16.8f},
            {0, {0.98f,0.97f,0.95f}, {0.88f,0.12f,0.06f}, {0.06f,0.06f,0.08f}, {0.98f,0.96f,0.92f}, 1.12f, -0.42f, 0.65f, 19.3f},
            {2, {0.07f,0.075f,0.09f},{0.95f,0.28f,0.06f}, {0.97f,0.96f,0.94f}, {0.90f,0.90f,0.88f}, 0.94f, -0.56f, 0.69f, 22.1f},
            {5, {0.94f,0.96f,0.99f}, {0.96f,0.92f,0.82f}, {0.78f,0.82f,0.86f}, {0.96f,0.98f,1.00f}, 0.88f, -0.31f, 0.75f, 25.4f},
            {1, {0.97f,0.95f,0.90f}, {0.94f,0.24f,0.05f}, {0.05f,0.05f,0.07f}, {0.96f,0.93f,0.86f}, 1.00f, -0.68f, 0.61f, 28.9f},
            {4, {0.98f,0.98f,0.97f}, {0.92f,0.11f,0.07f}, {0.95f,0.95f,0.94f}, {0.98f,0.98f,0.97f}, 0.90f, -0.48f, 0.71f, 31.6f},
            {3, {0.98f,0.78f,0.20f}, {1.00f,0.90f,0.44f}, {0.82f,0.54f,0.10f}, {0.99f,0.89f,0.50f}, 1.04f, -0.36f, 0.67f, 34.2f},
            {0, {0.96f,0.95f,0.92f}, {0.91f,0.19f,0.05f}, {0.07f,0.07f,0.09f}, {0.96f,0.94f,0.89f}, 0.86f, -0.74f, 0.63f, 37.8f}
        };

        Mulberry32 rand(9001);
        for (int i = 0; i < MAX_KOI; ++i) {
            KoiEntity k = templates[i];
            float ang = (static_cast<float>(i) / static_cast<float>(MAX_KOI)) * kTwoPi + 0.35f;
            float rad = 1.05f + rand.Next() * 2.15f;
            k.x = std::cos(ang) * rad * 1.35f;
            k.y = std::sin(ang) * rad * 0.80f;
            k.z = k.baseDepth;
            k.targetZ = k.baseDepth;
            k.heading = ang + kPi * 0.55f;
            k.curSpeed = k.baseSpeed;
            k.swimPhase = rand.Next() * 20.0f;
            k.wanderAng = k.heading;
            k.wanderTimer = rand.Next() * 3.0f;
            m_kois.push_back(k);
        }

        ResetLilyPads();
        AddRipple(0.3f, -0.15f, 5.0f, 0.72f);
    }

    void ResetLilyPads() {
        m_draggedPad = -1;
        m_pads = {
            {-3.05f,  1.48f, 0.055f, 0,0, 0.52f, 0.60f, 0, 0.15f, true,  0.76f, 0.2f},
            {-2.32f,  1.88f, 0.055f, 0,0, 0.36f, 2.40f, 0, 0.68f, false, 0.00f, 1.5f},
            { 3.00f, -1.38f, 0.055f, 0,0, 0.54f, 3.30f, 0, 0.28f, true,  0.78f, 3.9f},
            { 2.28f, -1.82f, 0.055f, 0,0, 0.36f, 1.10f, 0, 0.78f, false, 0.00f, 5.1f},
            { 3.12f,  1.48f, 0.055f, 0,0, 0.46f, 5.10f, 0, 0.45f, true,  0.68f, 4.4f},
            {-2.92f, -1.52f, 0.055f, 0,0, 0.42f, 1.85f, 0, 0.35f, false, 0.00f, 0.9f},
            {-3.42f, -0.42f, 0.055f, 0,0, 0.48f, 4.20f, 0, 0.52f, true,  0.70f, 2.3f},
            { 2.42f,  1.84f, 0.055f, 0,0, 0.34f, 0.35f, 0, 0.72f, false, 0.00f, 5.8f},
            { 3.40f,  0.22f, 0.055f, 0,0, 0.46f, 2.85f, 0, 0.22f, true,  0.68f, 1.1f},
            {-2.12f, -1.84f, 0.055f, 0,0, 0.35f, 3.95f, 0, 0.62f, false, 0.00f, 3.4f},
            {-0.45f,  1.78f, 0.055f, 0,0, 0.44f, 1.45f, 0, 0.38f, true,  0.66f, 4.9f},
            { 0.55f, -1.78f, 0.055f, 0,0, 0.38f, 5.60f, 0, 0.55f, false, 0.00f, 2.7f}
        };
    }

    void AddRipple(float wx, float wy, float radiusCells, float strength) {
        float u = (wx + POND_HALF_X) / (2.0f * POND_HALF_X);
        float v = (wy + POND_HALF_Y) / (2.0f * POND_HALF_Y);
        int cx = static_cast<int>(u * SIM_W);
        int cy = static_cast<int>(v * SIM_H);
        int r = static_cast<int>(std::ceil(radiusCells));
        for (int dy = -r; dy <= r; ++dy) {
            int y = cy + dy;
            if (y <= 1 || y >= SIM_H - 2) continue;
            for (int dx = -r; dx <= r; ++dx) {
                int x = cx + dx;
                if (x <= 1 || x >= SIM_W - 2) continue;
                float dist = std::hypot(static_cast<float>(dx), static_cast<float>(dy));
                if (dist < radiusCells) {
                    float w = std::cos((dist / radiusCells) * kPi * 0.5f);
                    m_waveCurr[y * SIM_W + x] += strength * w * w;
                }
            }
        }
    }

    void StepWaveSimulation() {
        const float damp = 0.982f;
        for (int y = 1; y < SIM_H - 1; ++y) {
            int row = y * SIM_W;
            for (int x = 1; x < SIM_W - 1; ++x) {
                int idx = row + x;
                float avg = (m_waveCurr[idx - 1] + m_waveCurr[idx + 1] +
                             m_waveCurr[idx - SIM_W] + m_waveCurr[idx + SIM_W]) * 0.5f;
                m_waveNext[idx] = std::clamp((avg - m_wavePrev[idx]) * damp, -1.6f, 1.6f);
            }
        }
        m_wavePrev.swap(m_waveCurr);
        m_waveCurr.swap(m_waveNext);

        for (int y = 0; y < SIM_H; ++y) {
            int ym = (y > 0) ? y - 1 : 0;
            int yp = (y < SIM_H - 1) ? y + 1 : SIM_H - 1;
            for (int x = 0; x < SIM_W; ++x) {
                int xm = (x > 0) ? x - 1 : 0;
                int xp = (x < SIM_W - 1) ? x + 1 : SIM_W - 1;
                int idx = y * SIM_W + x;
                float h = m_waveCurr[idx];
                float gx = (m_waveCurr[y * SIM_W + xp] - m_waveCurr[y * SIM_W + xm]) * 2.6f;
                float gy = (m_waveCurr[yp * SIM_W + x] - m_waveCurr[ym * SIM_W + x]) * 2.6f;
                size_t p = static_cast<size_t>(idx) * 4;
                m_waveUpload[p + 0] = h;
                m_waveUpload[p + 1] = gx;
                m_waveUpload[p + 2] = gy;
                m_waveUpload[p + 3] = 1.0f;
            }
        }
    }

    float SampleWaveHeight(float wx, float wy) const {
        float u = std::clamp((wx + POND_HALF_X) / (2.0f * POND_HALF_X), 0.0f, 0.999f);
        float v = std::clamp((wy + POND_HALF_Y) / (2.0f * POND_HALF_Y), 0.0f, 0.999f);
        int x = static_cast<int>(u * SIM_W);
        int y = static_cast<int>(v * SIM_H);
        return m_waveCurr[y * SIM_W + x] * 0.055f;
    }

    void RefreshCameraAndPadCircles(uint32_t outW, uint32_t outH) {
        const float aspect = static_cast<float>(std::max<uint32_t>(1, outW)) / static_cast<float>(std::max<uint32_t>(1, outH));
        const float fov = 0.65f;
        float camDist = (aspect < 1.35f) ? (6.45f * (1.35f / std::max(0.65f, aspect)) * 0.88f)
                                         : (6.35f - std::min(1.05f, (aspect - 1.35f) * 0.42f));

        m_eye[0] = 0.0f;
        m_eye[1] = 0.0f;
        m_eye[2] = camDist;
        const float center[3] = {0.0f, 0.0f, -0.35f};
        const float up[3] = {0.0f, 1.0f, 0.0f};
        float dummyR[3]{}, dummyU[3]{}, dummyF[3]{};

        m_vp = MatMul(MatPerspectiveRH_ZO(fov, aspect, 0.2f, 35.0f), MatLookAtRH(m_eye, center, up, dummyR, dummyU, dummyF));
        m_invVp = MatInvert(m_vp);
        UpdatePadScreenCircles();
    }

    bool ScreenToWaterPlane(float normU, float normV, float& outX, float& outY) const {
        float ndcX = normU * 2.0f - 1.0f;
        float ndcY = 1.0f - normV * 2.0f;
        auto unproject = [&](float ndcZ, float out[3]) {
            const auto& m = m_invVp;
            float w = m[3] * ndcX + m[7] * ndcY + m[11] * ndcZ + m[15];
            if (std::fabs(w) < 1e-6f) w = 1e-6f;
            out[0] = (m[0] * ndcX + m[4] * ndcY + m[8]  * ndcZ + m[12]) / w;
            out[1] = (m[1] * ndcX + m[5] * ndcY + m[9]  * ndcZ + m[13]) / w;
            out[2] = (m[2] * ndcX + m[6] * ndcY + m[10] * ndcZ + m[14]) / w;
        };
        float pNear[3], pFar[3];
        unproject(0.0f, pNear);
        unproject(1.0f, pFar);
        float dz = pFar[2] - pNear[2];
        if (std::fabs(dz) < 1e-5f) return false;
        float t = -pNear[2] / dz;
        if (t < 0.0f) return false;
        outX = pNear[0] + (pFar[0] - pNear[0]) * t;
        outY = pNear[1] + (pFar[1] - pNear[1]) * t;
        return true;
    }

    void OnPointerClick(float normU, float normV) {
        float wx = 0.0f, wy = 0.0f;
        if (!ScreenToWaterPlane(normU, normV, wx, wy)) return;
        AddRipple(wx, wy, 5.8f, 1.05f);

        const size_t activeCount = std::min(m_kois.size(), static_cast<size_t>(FishDensityToCount(m_fishDensity)));
        for (size_t i = 0; i < activeCount; ++i) {
            auto& k = m_kois[i];
            float d = std::hypot(k.x - wx, k.y - wy);
            if (d < 1.35f && m_pellets.empty()) {
                k.burst = std::min(1.0f, k.burst + (1.35f - d) * 0.78f);
                k.wanderAng = std::atan2(k.y - wy, k.x - wx);
            }
        }
    }

    void OnPointerMove(float normU, float normV) {
        float wx = 0.0f, wy = 0.0f;
        if (!ScreenToWaterPlane(normU, normV, wx, wy)) return;
        AddRipple(wx, wy, 3.0f, 0.24f);
    }

    void FeedKoiAt(float normU, float normV) {
        float wx = 0.0f, wy = 0.0f;
        if (!ScreenToWaterPlane(normU, normV, wx, wy)) return;
        auto next01 = [&]() {
            m_rngState = m_rngState * 1664525u + 1013904223u;
            return static_cast<float>(m_rngState >> 8) / 16777216.0f;
        };
        float maxX = std::max(1.0f, m_visHalfX - 0.35f);
        float maxY = std::max(1.0f, m_visHalfY - 0.35f);
        wx = std::clamp(wx, -maxX, maxX);
        wy = std::clamp(wy, -maxY, maxY);

        for (int i = 0; i < 6; ++i) {
            float a = next01() * kTwoPi;
            float d = 0.08f + next01() * 0.46f;
            FoodPellet p{};
            p.x = std::clamp(wx + std::cos(a) * d, -maxX, maxX);
            p.y = std::clamp(wy + std::sin(a) * d, -maxY, maxY);
            p.vx = std::cos(a) * (0.04f + next01() * 0.08f);
            p.vy = std::sin(a) * (0.04f + next01() * 0.08f);
            m_pellets.push_back(p);
            AddRipple(p.x, p.y, 2.8f, 0.36f);
        }
        if (m_pellets.size() > 28) {
            m_pellets.erase(m_pellets.begin(), m_pellets.begin() + (m_pellets.size() - 28));
        }
    }

    void BeginPadDrag(int padIdx, float normU, float normV) {
        const int activePads = std::min(static_cast<int>(m_pads.size()), LilyPadDensityToCount(m_lilyPadDensity));
        if (padIdx < 0 || padIdx >= activePads) return;
        float wx = 0.0f, wy = 0.0f;
        if (!ScreenToWaterPlane(normU, normV, wx, wy)) return;
        m_draggedPad = padIdx;
        m_dragTargetX = wx;
        m_dragTargetY = wy;
        m_dragOffX = m_pads[padIdx].x - wx;
        m_dragOffY = m_pads[padIdx].y - wy;
        AddRipple(m_pads[padIdx].x, m_pads[padIdx].y, 3.6f, 0.35f);
    }

    void UpdatePadDrag(float normU, float normV) {
        const int activePads = std::min(static_cast<int>(m_pads.size()), LilyPadDensityToCount(m_lilyPadDensity));
        if (m_draggedPad < 0 || m_draggedPad >= activePads) return;
        float wx = 0.0f, wy = 0.0f;
        if (!ScreenToWaterPlane(normU, normV, wx, wy)) return;
        m_dragTargetX = wx;
        m_dragTargetY = wy;
    }

    void EndPadDrag(float normU, float normV) {
        const int activePads = std::min(static_cast<int>(m_pads.size()), LilyPadDensityToCount(m_lilyPadDensity));
        if (m_draggedPad >= 0 && m_draggedPad < activePads) {
            float wx = 0.0f, wy = 0.0f;
            if (ScreenToWaterPlane(normU, normV, wx, wy)) {
                m_dragTargetX = wx;
                m_dragTargetY = wy;
            }
            auto& p = m_pads[m_draggedPad];
            float spd = std::hypot(p.vx, p.vy);
            if (spd > 4.2f) {
                p.vx *= (4.2f / spd);
                p.vy *= (4.2f / spd);
            }
        }
        m_draggedPad = -1;
    }

    int HitTestPadScreen(float normU, float normV) const {
        std::lock_guard<std::mutex> lock(m_padMutex);
        int bestIdx = -1;
        float bestDistSq = 1.0f;
        for (int i = 0; i < MAX_PADS; ++i) {
            const auto& p = m_padCircles[i];
            if (!p.valid || p.rU <= 1e-4f || p.rV <= 1e-4f) continue;
            float dx = (normU - p.u) / (p.rU * 1.06f);
            float dy = (normV - p.v) / (p.rV * 1.06f);
            float d2 = dx * dx + dy * dy;
            if (d2 <= 1.0f && d2 < bestDistSq) {
                bestDistSq = d2;
                bestIdx = i;
            }
        }
        return bestIdx;
    }

    void UpdatePadScreenCircles() {
        const int activePads = std::min(static_cast<int>(m_pads.size()), LilyPadDensityToCount(m_lilyPadDensity));
        std::array<PadScreenCircle, MAX_PADS> nextCircles{};
        for (int i = 0; i < MAX_PADS; ++i) {
            if (i >= activePads) continue;
            const auto& pad = m_pads[i];
            float cu = 0.0f, cv = 0.0f, eu = 0.0f, ev = 0.0f, nu = 0.0f, nv = 0.0f;
            if (ProjectPoint(m_vp, pad.x, pad.y, pad.z, cu, cv) &&
                ProjectPoint(m_vp, pad.x + pad.radius, pad.y, pad.z, eu, ev) &&
                ProjectPoint(m_vp, pad.x, pad.y + pad.radius, pad.z, nu, nv)) {
                nextCircles[i].u = cu;
                nextCircles[i].v = cv;
                nextCircles[i].rU = std::fabs(eu - cu);
                nextCircles[i].rV = std::fabs(nv - cv);
                nextCircles[i].valid = true;
            }
        }
        std::lock_guard<std::mutex> lock(m_padMutex);
        m_padCircles = nextCircles;
    }

    void UpdateSimulation(float dt, float elapsed) {
        auto next01 = [&]() {
            m_rngState = m_rngState * 1664525u + 1013904223u;
            return static_cast<float>(m_rngState >> 8) / 16777216.0f;
        };

        if (m_rainIntensity > 0.01f) {
            m_rainAccum += dt * (2.5f + m_rainIntensity * 18.0f);
            while (m_rainAccum >= 1.0f) {
                m_rainAccum -= 1.0f;
                AddRipple((next01() * 2.0f - 1.0f) * 6.5f, (next01() * 2.0f - 1.0f) * 4.0f,
                          2.4f + next01() * 1.6f, 0.28f + next01() * 0.30f);
            }
        }

        m_waveAccum += dt;
        int steps = 0;
        while (m_waveAccum >= (1.0f / 60.0f) && steps < 4) {
            StepWaveSimulation();
            m_waveAccum -= (1.0f / 60.0f);
            ++steps;
        }

        // Lily pad water-surface physics
        {
            const size_t activePadCount = std::min(m_pads.size(), static_cast<size_t>(LilyPadDensityToCount(m_lilyPadDensity)));
            if (m_draggedPad >= static_cast<int>(activePadCount)) m_draggedPad = -1;

            const float aspect = static_cast<float>(m_width) / std::max(1.0f, static_cast<float>(m_height));
            const float fov = 0.65f;
            float camDist = (aspect < 1.35f) ? (6.45f * (1.35f / std::max(0.65f, aspect)) * 0.88f)
                                             : (6.35f - std::min(1.05f, (aspect - 1.35f) * 0.42f));
            m_visHalfY = camDist * std::tan(fov * 0.5f);
            m_visHalfX = m_visHalfY * aspect;

            const float dragDamp = std::exp(-dt * 3.4f);
            const float rotDamp  = std::exp(-dt * 2.8f);

            for (size_t i = 0; i < activePadCount; ++i) {
                auto& pad = m_pads[i];
                if (static_cast<int>(i) == m_draggedPad) {
                    float limX = m_visHalfX + pad.radius * 0.25f;
                    float limY = m_visHalfY + pad.radius * 0.25f;
                    float tx = std::clamp(m_dragTargetX + m_dragOffX, -limX, limX);
                    float ty = std::clamp(m_dragTargetY + m_dragOffY, -limY, limY);
                    float prevX = pad.x, prevY = pad.y;
                    float follow = 1.0f - std::exp(-dt * 28.0f);
                    pad.x += (tx - pad.x) * follow;
                    pad.y += (ty - pad.y) * follow;
                    pad.vx = (pad.x - prevX) / std::max(0.001f, dt);
                    pad.vy = (pad.y - prevY) / std::max(0.001f, dt);
                    pad.vrot += (pad.vx * 0.06f - pad.vy * 0.06f) * dt;
                } else {
                    pad.vx *= dragDamp;
                    pad.vy *= dragDamp;
                    pad.x += pad.vx * dt + std::cos(elapsed * 0.42f + pad.phase) * 0.014f * dt;
                    pad.y += pad.vy * dt + std::sin(elapsed * 0.36f + pad.phase * 1.2f) * 0.012f * dt;

                    float safeX = std::max(0.4f, m_visHalfX - pad.radius * 0.88f);
                    float safeY = std::max(0.4f, m_visHalfY - pad.radius * 0.88f);
                    const float springK = 16.0f;
                    if (pad.x >  safeX) pad.vx -= (pad.x - safeX) * springK * dt;
                    if (pad.x < -safeX) pad.vx -= (pad.x + safeX) * springK * dt;
                    if (pad.y >  safeY) pad.vy -= (pad.y - safeY) * springK * dt;
                    if (pad.y < -safeY) pad.vy -= (pad.y + safeY) * springK * dt;
                }

                pad.vrot *= rotDamp;
                pad.rot += pad.vrot * dt + std::sin(elapsed * 0.24f + pad.phase) * 0.018f * dt;
            }

            for (int iter = 0; iter < 3; ++iter) {
                for (size_t i = 0; i < activePadCount; ++i) {
                    for (size_t j = i + 1; j < activePadCount; ++j) {
                        auto& a = m_pads[i];
                        auto& b = m_pads[j];
                        float dx = b.x - a.x;
                        float dy = b.y - a.y;
                        float dist = std::hypot(dx, dy);
                        float minDist = a.radius + b.radius + 0.04f;
                        if (dist < minDist) {
                            float nx = (dist > 1e-4f) ? (dx / dist) : 1.0f;
                            float ny = (dist > 1e-4f) ? (dy / dist) : 0.0f;
                            float overlap = minDist - dist;

                            bool aDrag = (static_cast<int>(i) == m_draggedPad);
                            bool bDrag = (static_cast<int>(j) == m_draggedPad);
                            float invMa = aDrag ? 0.0f : (1.0f / (a.radius * a.radius));
                            float invMb = bDrag ? 0.0f : (1.0f / (b.radius * b.radius));
                            float invSum = invMa + invMb;
                            if (invSum <= 1e-6f) continue;

                            float sepA = overlap * (invMa / invSum);
                            float sepB = overlap * (invMb / invSum);
                            a.x -= nx * sepA; a.y -= ny * sepA;
                            b.x += nx * sepB; b.y += ny * sepB;

                            float rvx = b.vx - a.vx;
                            float rvy = b.vy - a.vy;
                            float vn = rvx * nx + rvy * ny;
                            if (vn < 0.0f) {
                                float restitution = 0.25f;
                                float jImp = -(1.0f + restitution) * vn / invSum;
                                a.vx -= nx * jImp * invMa; a.vy -= ny * jImp * invMa;
                                b.vx += nx * jImp * invMb; b.vy += ny * jImp * invMb;

                                float vt = -rvx * ny + rvy * nx;
                                a.vrot -= vt * 0.14f;
                                b.vrot += vt * 0.14f;

                                if (iter == 0 && -vn > 0.35f) {
                                    float mx = a.x + nx * a.radius;
                                    float my = a.y + ny * a.radius;
                                    AddRipple(mx, my, 2.8f, std::min(0.45f, -vn * 0.16f));
                                }
                            }
                        }
                    }
                }
            }

            for (size_t i = 0; i < activePadCount; ++i) {
                auto& pad = m_pads[i];
                float spd = std::hypot(pad.vx, pad.vy);
                pad.rippleTimer -= dt;
                if (spd > 0.22f && pad.rippleTimer <= 0.0f) {
                    pad.rippleTimer = 0.06f;
                    float wakeX = pad.x - (pad.vx / spd) * pad.radius * 0.55f;
                    float wakeY = pad.y - (pad.vy / spd) * pad.radius * 0.55f;
                    AddRipple(wakeX, wakeY, 3.0f, std::min(0.48f, spd * 0.14f));
                }
                pad.z = 0.055f + std::clamp(SampleWaveHeight(pad.x, pad.y) * 0.65f, -0.020f, 0.045f);
                pad.tiltX = std::clamp((SampleWaveHeight(pad.x + 0.18f, pad.y) - SampleWaveHeight(pad.x - 0.18f, pad.y)) * 0.72f, -0.14f, 0.14f);
                pad.tiltY = std::clamp((SampleWaveHeight(pad.x, pad.y + 0.18f) - SampleWaveHeight(pad.x, pad.y - 0.18f)) * 0.72f, -0.14f, 0.14f);
            }
        }

        // Pellets
        for (size_t i = m_pellets.size(); i-- > 0;) {
            auto& p = m_pellets[i];
            p.age += dt;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            p.vx *= 0.985f;
            p.vy *= 0.985f;
            if (p.eaten || p.age > 24.0f) {
                m_pellets.erase(m_pellets.begin() + static_cast<ptrdiff_t>(i));
            }
        }

        // Koi steering
        const size_t activeCount = std::min(m_kois.size(), static_cast<size_t>(FishDensityToCount(m_fishDensity)));
        float aspect = static_cast<float>(m_width) / std::max(1.0f, static_cast<float>(m_height));
        float boundX = std::clamp(2.2f * aspect, 2.4f, 6.4f);
        float boundY = 2.45f;

        for (size_t i = 0; i < activeCount; ++i) {
            auto& k = m_kois[i];
            k.burst = std::max(0.0f, k.burst - dt * 0.72f);
            k.wanderTimer -= dt;
            if (k.wanderTimer <= 0.0f) {
                k.wanderTimer = 1.6f + next01() * 2.8f;
                k.wanderAng = k.heading + (next01() - 0.5f) * 1.65f;
            }

            FoodPellet* nearestPellet = nullptr;
            float nearestDist = 5.2f;
            for (auto& p : m_pellets) {
                if (p.eaten) continue;
                float d = std::hypot(p.x - k.x, p.y - k.y);
                if (d < nearestDist) { nearestDist = d; nearestPellet = &p; }
            }

            float desiredHeading = k.wanderAng;
            if (nearestPellet) {
                desiredHeading = std::atan2(nearestPellet->y - k.y, nearestPellet->x - k.x);
                k.targetZ = -0.14f;
                if (nearestDist < 0.36f) {
                    nearestPellet->eaten = true;
                    AddRipple(nearestPellet->x, nearestPellet->y, 4.4f, 0.78f);
                    k.burst = std::max(k.burst, 0.35f);
                }
            } else {
                k.targetZ = k.baseDepth + std::sin(elapsed * 0.5f + k.seed) * 0.08f;
            }

            float steerX = std::cos(desiredHeading), steerY = std::sin(desiredHeading);
            if (std::fabs(k.x) > boundX * 0.72f) steerX -= (k.x > 0 ? 1.0f : -1.0f) * ((std::fabs(k.x) - boundX * 0.72f) * 1.9f);
            if (std::fabs(k.y) > boundY * 0.72f) steerY -= (k.y > 0 ? 1.0f : -1.0f) * ((std::fabs(k.y) - boundY * 0.72f) * 2.2f);

            for (size_t j = 0; j < activeCount; ++j) {
                if (i == j) continue;
                float dx = k.x - m_kois[j].x, dy = k.y - m_kois[j].y;
                float d = std::hypot(dx, dy);
                if (d < 0.92f && d > 0.001f) {
                    float push = (0.92f - d) * 1.15f;
                    steerX += (dx / d) * push;
                    steerY += (dy / d) * push;
                }
            }

            desiredHeading = std::atan2(steerY, steerX);
            float diff = WrapAngle(desiredHeading - k.heading);
            float maxTurn = (1.55f + k.burst * 1.5f + (nearestPellet ? 0.9f : 0.0f)) * dt;
            float deltaH = std::clamp(diff * 2.2f * dt, -maxTurn, maxTurn);
            k.heading = WrapAngle(k.heading + deltaH);

            float targetTurnBend = std::clamp((deltaH / std::max(0.001f, dt)) * 0.75f, -1.0f, 1.0f);
            k.turnBend += (targetTurnBend - k.turnBend) * std::min(1.0f, dt * 6.0f);

            float targetSpeed = k.baseSpeed * (1.0f + k.burst * 1.35f + (nearestPellet ? 0.55f : 0.0f));
            k.curSpeed += (targetSpeed - k.curSpeed) * std::min(1.0f, dt * 4.0f);
            k.x += std::cos(k.heading) * k.curSpeed * dt;
            k.y += std::sin(k.heading) * k.curSpeed * dt;

            float prevZ = k.z;
            k.z += (k.targetZ - k.z) * std::min(1.0f, dt * 2.2f);
            float koiTargetPitch = std::clamp(((k.z - prevZ) / std::max(0.001f, dt)) * 0.45f, -0.28f, 0.28f);
            k.pitch += (koiTargetPitch - k.pitch) * std::min(1.0f, dt * 5.0f);
            k.swimPhase += dt * (4.2f + k.curSpeed * 4.8f);

            k.wakeTimer -= dt;
            if (k.z > -0.38f && k.wakeTimer <= 0.0f) {
                k.wakeTimer = 0.082f;
                AddRipple(k.x + std::cos(k.heading) * 0.22f, k.y + std::sin(k.heading) * 0.22f,
                          2.6f, (0.38f + k.z) * 0.36f * (0.6f + k.burst * 0.8f));
            }
        }
    }

    void UploadRippleTexture() {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_context->Map(m_rippleTex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            const size_t rowBytes = static_cast<size_t>(SIM_W) * 4 * sizeof(float);
            auto* dst = static_cast<uint8_t*>(mapped.pData);
            const auto* src = reinterpret_cast<const uint8_t*>(m_waveUpload.data());
            for (int y = 0; y < SIM_H; ++y) {
                std::memcpy(dst + static_cast<size_t>(y) * mapped.RowPitch, src + static_cast<size_t>(y) * rowBytes, rowBytes);
            }
            m_context->Unmap(m_rippleTex.Get(), 0);
        }
    }

    void RenderScenePasses(ID3D11RenderTargetView* targetRtv, uint32_t outW, uint32_t outH, float elapsedSec) {
        UploadRippleTexture();

        const MoodPreset mood = GetMoodPreset(m_mood);
        const size_t activeCount    = std::min(m_kois.size(), static_cast<size_t>(FishDensityToCount(m_fishDensity)));
        const size_t activePadCount = std::min(m_pads.size(), static_cast<size_t>(LilyPadDensityToCount(m_lilyPadDensity)));
        const float aspect = static_cast<float>(outW) / std::max(1.0f, static_cast<float>(outH));

        RefreshCameraAndPadCircles(outW, outH);

        auto updateFrameCB = [&](uint32_t resW, uint32_t resH) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_cbFrame.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                auto* cb = static_cast<FrameCBData*>(mapped.pData);
                std::memset(cb, 0, sizeof(FrameCBData));
                std::memcpy(cb->vp, m_vp.data(), sizeof(cb->vp));
                cb->resolutionTime[0] = static_cast<float>(resW);
                cb->resolutionTime[1] = static_cast<float>(resH);
                cb->resolutionTime[2] = elapsedSec;
                cb->resolutionTime[3] = aspect;
                cb->pondInfo[0] = POND_HALF_X;
                cb->pondInfo[1] = POND_HALF_Y;
                cb->pondInfo[2] = mood.causticStrength;
                cb->pondInfo[3] = mood.specStrength;
                cb->eyePos[0] = m_eye[0]; cb->eyePos[1] = m_eye[1]; cb->eyePos[2] = m_eye[2];
                cb->eyePos[3] = static_cast<float>(activeCount);
                cb->lightDir[3] = (m_floorStyle == 1) ? 1.0f : 0.0f;
                for (int c = 0; c < 3; ++c) {
                    cb->lightDir[c]   = mood.lightDir[c];
                    cb->sunColor[c]   = mood.sunColor[c];
                    cb->ambient[c]    = mood.ambient[c];
                    cb->absorb[c]     = mood.absorb[c];
                    cb->scatter[c]    = mood.scatter[c];
                    cb->skyZenith[c]  = mood.skyZenith[c];
                    cb->skyHorizon[c] = mood.skyHorizon[c];
                    cb->canopyDark[c] = mood.canopyDark[c];
                    cb->canopyLit[c]  = mood.canopyLit[c];
                }
                for (int i = 0; i < MAX_KOI; ++i) {
                    if (i < static_cast<int>(activeCount)) {
                        cb->koiShadows[i][0] = m_kois[i].x;
                        cb->koiShadows[i][1] = m_kois[i].y;
                        cb->koiShadows[i][2] = m_kois[i].heading;
                        cb->koiShadows[i][3] = m_kois[i].scale;
                        cb->koiDepths[i][0]  = m_kois[i].z;
                        cb->koiDepths[i][1]  = 1.0f;
                    }
                }
                for (int j = 0; j < MAX_PADS; ++j) {
                    if (j < static_cast<int>(activePadCount)) {
                        cb->padShadows[j][0] = m_pads[j].x;
                        cb->padShadows[j][1] = m_pads[j].y;
                        cb->padShadows[j][2] = m_pads[j].radius;
                        cb->padShadows[j][3] = 0.0f;
                    }
                }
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

        auto bindMesh = [&](const GpuMesh& mesh) {
            UINT offset = 0;
            ID3D11Buffer* vb = mesh.vb.Get();
            m_context->IASetVertexBuffers(0, 1, &vb, &mesh.stride, &offset);
            m_context->IASetIndexBuffer(mesh.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        };

        ID3D11Buffer* cbs[2] = {m_cbFrame.Get(), m_cbObject.Get()};
        ID3D11SamplerState* samp = m_samplerLinear.Get();
        ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};

        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->RSSetState(m_rsNoCull.Get());
        m_context->OMSetDepthStencilState(m_dssDefault.Get(), 0);
        m_context->VSSetConstantBuffers(0, 2, cbs);
        m_context->PSSetConstantBuffers(0, 2, cbs);
        m_context->PSSetSamplers(0, 1, &samp);

        // PASS 1: Cached Static DoF Riverbed + Fast Dynamic Caustics/Shadows + Razor-Sharp 3D Koi
        {
            updateFrameCB(m_sceneWidth, m_sceneHeight);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(m_sceneWidth), static_cast<float>(m_sceneHeight), 0, 1};
            m_context->RSSetViewports(1, &vp);

            const bool needBedBake = m_bedCacheDirty
                || m_cachedBedW != m_sceneWidth
                || m_cachedBedH != m_sceneHeight
                || m_cachedBedFloorStyle != m_floorStyle
                || m_cachedBedMood != m_mood;

            if (needBedBake) {
                const float clearBed[4] = {mood.scatter[0], mood.scatter[1], mood.scatter[2], -1.52f};
                ID3D11RenderTargetView* rawRtv = m_bedRawRtv.Get();
                m_context->PSSetShaderResources(0, 2, nullSrvs);
                m_context->OMSetRenderTargets(1, &rawRtv, m_underwaterDsv.Get());
                m_context->ClearRenderTargetView(rawRtv, clearBed);
                m_context->ClearDepthStencilView(m_underwaterDsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
                m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

                m_context->IASetInputLayout(m_ilBed.Get());
                m_context->VSSetShader(m_vsBed.Get(), nullptr, 0);
                m_context->PSSetShader(m_psBed.Get(), nullptr, 0);
                bindMesh(m_bedFloorMesh);
                m_context->DrawIndexed(m_bedFloorMesh.indexCount, 0, 0);
                if (m_floorStyle == 1) {
                    bindMesh(m_bouldersMesh);
                    m_context->DrawIndexed(m_bouldersMesh.indexCount, 0, 0);
                }

                // Separable 9-tap Optical Depth-of-Field Blur -> cached in m_bedCacheTex (RGBA16F)
                float resScale = static_cast<float>(m_sceneHeight) / 1080.0f;
                float blurTapPx = ((m_floorStyle == 1) ? 2.45f : 1.75f) * resScale;

                m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
                m_context->IASetInputLayout(nullptr);
                m_context->VSSetShader(m_vsDofBlur.Get(), nullptr, 0);
                m_context->PSSetShader(m_psDofBlur.Get(), nullptr, 0);

                {
                    ID3D11RenderTargetView* hRtv = m_bedBlurHRtv.Get();
                    ID3D11ShaderResourceView* src = m_bedRawSrv.Get();
                    m_context->PSSetShaderResources(0, 2, nullSrvs);
                    m_context->OMSetRenderTargets(1, &hRtv, nullptr);
                    m_context->PSSetShaderResources(0, 1, &src);
                    ObjectCBData blurCb{};
                    blurCb.posScale[0] = blurTapPx / static_cast<float>(m_sceneWidth);
                    setObjCB(blurCb);
                    m_context->Draw(3, 0);
                }

                {
                    ID3D11RenderTargetView* cRtv = m_bedCacheRtv.Get();
                    ID3D11ShaderResourceView* src = m_bedBlurHSrv.Get();
                    m_context->PSSetShaderResources(0, 2, nullSrvs);
                    m_context->OMSetRenderTargets(1, &cRtv, nullptr);
                    m_context->PSSetShaderResources(0, 1, &src);
                    ObjectCBData blurCb{};
                    blurCb.posScale[1] = blurTapPx / static_cast<float>(m_sceneHeight);
                    setObjCB(blurCb);
                    m_context->Draw(3, 0);
                    m_context->PSSetShaderResources(0, 2, nullSrvs);
                }

                m_bedCacheDirty = false;
                m_cachedBedW = m_sceneWidth;
                m_cachedBedH = m_sceneHeight;
                m_cachedBedFloorStyle = m_floorStyle;
                m_cachedBedMood = m_mood;
            }

            // Every-frame dynamic bed pass: 1 fullscreen triangle reading m_bedCacheTex
            // and applying ONLY dynamic underwater caustics + koi/pad shadows
            {
                ID3D11RenderTargetView* uRtv = m_underwaterRtv.Get();
                ID3D11ShaderResourceView* srvs[2] = {m_bedCacheSrv.Get(), m_rippleSrv.Get()};
                m_context->PSSetShaderResources(0, 2, nullSrvs);
                m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
                m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
                m_context->OMSetRenderTargets(1, &uRtv, nullptr);
                m_context->IASetInputLayout(nullptr);
                m_context->VSSetShader(m_vsBedDyn.Get(), nullptr, 0);
                m_context->PSSetShader(m_psBedDyn.Get(), nullptr, 0);
                m_context->PSSetShaderResources(0, 2, srvs);

                const float tanHalfFov = std::tan(0.65f * 0.5f);
                ObjectCBData dynCb{};
                dynCb.posScale[0] = tanHalfFov * aspect;
                dynCb.posScale[1] = tanHalfFov;
                dynCb.posScale[2] = m_eye[2];
                setObjCB(dynCb);
                m_context->Draw(3, 0);
                m_context->PSSetShaderResources(0, 2, nullSrvs);
            }

            // Articulated 3D Nishikigoi Koi
            ID3D11RenderTargetView* rtv = m_underwaterRtv.Get();
            m_context->OMSetDepthStencilState(m_dssDefault.Get(), 0);
            m_context->OMSetRenderTargets(1, &rtv, m_underwaterDsv.Get());
            m_context->ClearDepthStencilView(m_underwaterDsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);

            const float blendFactor[4] = {0, 0, 0, 0};
            m_context->OMSetBlendState(m_bsAlpha.Get(), blendFactor, 0xFFFFFFFF);
            m_context->IASetInputLayout(m_ilKoi.Get());
            m_context->VSSetShader(m_vsKoi.Get(), nullptr, 0);
            m_context->PSSetShader(m_psKoi.Get(), nullptr, 0);
            bindMesh(m_koiMesh);

            std::vector<size_t> order(activeCount);
            for (size_t i = 0; i < activeCount; ++i) order[i] = i;
            std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return m_kois[a].z < m_kois[b].z; });

            for (size_t idxK : order) {
                const auto& k = m_kois[idxK];
                ObjectCBData obj{};
                obj.posScale[0] = k.x; obj.posScale[1] = k.y; obj.posScale[2] = k.z; obj.posScale[3] = k.scale;
                obj.motion[0] = k.heading; obj.motion[1] = k.swimPhase; obj.motion[2] = k.turnBend; obj.motion[3] = k.pitch;
                obj.extra[0] = static_cast<float>(k.patternType); obj.extra[1] = k.seed;
                for (int c = 0; c < 3; ++c) {
                    obj.baseColor[c]   = k.base[c];
                    obj.patchColor[c]  = k.patch[c];
                    obj.accentColor[c] = k.accent[c];
                    obj.finColor[c]    = k.fin[c];
                }
                obj.baseColor[3] = 1.0f;
                setObjCB(obj);
                m_context->DrawIndexed(m_koiMesh.indexCount, 0, 0);
            }
        }

        // PASS 2: Refracted Reflective Water Plane -> BackBuffer
        {
            updateFrameCB(outW, outH);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(outW), static_cast<float>(outH), 0, 1};
            m_context->OMSetRenderTargets(1, &targetRtv, m_mainDsv.Get());
            m_context->RSSetViewports(1, &vp);
            const float clearCol[4] = {mood.scatter[0], mood.scatter[1], mood.scatter[2], 1.0f};
            m_context->ClearRenderTargetView(targetRtv, clearCol);
            m_context->ClearDepthStencilView(m_mainDsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
            m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

            ID3D11ShaderResourceView* srvs[2] = {m_underwaterSrv.Get(), m_rippleSrv.Get()};
            m_context->IASetInputLayout(m_ilWater.Get());
            m_context->VSSetShader(m_vsWater.Get(), nullptr, 0);
            m_context->PSSetShader(m_psWater.Get(), nullptr, 0);
            m_context->PSSetShaderResources(0, 2, srvs);
            bindMesh(m_waterMesh);
            m_context->DrawIndexed(m_waterMesh.indexCount, 0, 0);
            m_context->PSSetShaderResources(0, 2, nullSrvs);
        }

        // PASS 3: Above-Water 3D Objects (Lily Pads, Lotus Blossoms, Food Pellets)
        {
            m_context->ClearDepthStencilView(m_mainDsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);

            m_context->IASetInputLayout(m_ilPad.Get());
            m_context->VSSetShader(m_vsPad.Get(), nullptr, 0);
            m_context->PSSetShader(m_psPad.Get(), nullptr, 0);
            bindMesh(m_padMesh);

            for (size_t i = 0; i < activePadCount; ++i) {
                const auto& pad = m_pads[i];
                ObjectCBData obj{};
                obj.posScale[0] = pad.x; obj.posScale[1] = pad.y; obj.posScale[2] = pad.z; obj.posScale[3] = pad.radius;
                obj.motion[0] = pad.rot;
                obj.extra[0] = pad.hasLotus ? 1.0f : 0.0f;
                obj.extra[1] = pad.tint;
                obj.extra[2] = pad.tiltX;
                obj.extra[3] = pad.tiltY;
                obj.baseColor[0] = std::cos(2.2f) * 0.20f;
                obj.baseColor[1] = std::sin(2.2f) * 0.20f;
                setObjCB(obj);
                m_context->DrawIndexed(m_padMesh.indexCount, 0, 0);
            }

            m_context->IASetInputLayout(m_ilProp.Get());
            m_context->VSSetShader(m_vsProp.Get(), nullptr, 0);
            m_context->PSSetShader(m_psProp.Get(), nullptr, 0);
            bindMesh(m_lotusMesh);

            for (size_t i = 0; i < activePadCount; ++i) {
                const auto& pad = m_pads[i];
                if (!pad.hasLotus) continue;
                ObjectCBData obj{};
                obj.posScale[0] = pad.x + std::cos(pad.rot + 2.2f) * pad.radius * 0.20f;
                obj.posScale[1] = pad.y + std::sin(pad.rot + 2.2f) * pad.radius * 0.20f;
                obj.posScale[2] = pad.z + 0.012f;
                obj.posScale[3] = pad.lotusScale;
                obj.motion[0] = pad.rot * 0.5f;
                obj.baseColor[0] = 1.0f; obj.baseColor[1] = 1.0f; obj.baseColor[2] = 1.0f; obj.baseColor[3] = 1.0f;
                setObjCB(obj);
                m_context->DrawIndexed(m_lotusMesh.indexCount, 0, 0);
            }

            if (!m_pellets.empty()) {
                bindMesh(m_pelletMesh);
                for (const auto& p : m_pellets) {
                    ObjectCBData obj{};
                    obj.posScale[0] = p.x; obj.posScale[1] = p.y;
                    obj.posScale[2] = 0.012f + SampleWaveHeight(p.x, p.y);
                    obj.posScale[3] = 1.0f;
                    obj.motion[0] = p.age;
                    obj.baseColor[0] = 1.0f; obj.baseColor[1] = 1.0f; obj.baseColor[2] = 1.0f; obj.baseColor[3] = 1.0f;
                    setObjCB(obj);
                    m_context->DrawIndexed(m_pelletMesh.indexCount, 0, 0);
                }
            }
        }
    }

    void RunGpuTimestampBenchmark(ID3D11RenderTargetView* targetRtv, uint32_t outW, uint32_t outH, float elapsedSec) {
        D3D11_QUERY_DESC dqDesc{};
        dqDesc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
        D3D11_QUERY_DESC tsDesc{};
        tsDesc.Query = D3D11_QUERY_TIMESTAMP;

        ComPtr<ID3D11Query> qDisjoint, qStart, qEnd;
        if (FAILED(m_device->CreateQuery(&dqDesc, &qDisjoint)) ||
            FAILED(m_device->CreateQuery(&tsDesc, &qStart)) ||
            FAILED(m_device->CreateQuery(&tsDesc, &qEnd))) {
            return;
        }

        auto measureBatch = [&](int warmup, int iters, bool forceBake) -> double {
            std::vector<double> samples;
            samples.reserve(static_cast<size_t>(iters));
            for (int i = 0; i < warmup + iters; ++i) {
                if (forceBake) m_bedCacheDirty = true;
                m_context->Begin(qDisjoint.Get());
                m_context->End(qStart.Get());
                RenderScenePasses(targetRtv, outW, outH, elapsedSec + static_cast<float>(i) * (1.0f / 60.0f));
                m_context->End(qEnd.Get());
                m_context->End(qDisjoint.Get());
                m_context->Flush();

                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
                while (m_context->GetData(qDisjoint.Get(), &disjoint, sizeof(disjoint), 0) == S_FALSE) {
                    Sleep(0);
                }
                UINT64 t0 = 0, t1 = 0;
                while (m_context->GetData(qStart.Get(), &t0, sizeof(t0), 0) == S_FALSE) { Sleep(0); }
                while (m_context->GetData(qEnd.Get(),   &t1, sizeof(t1), 0) == S_FALSE) { Sleep(0); }

                if (i >= warmup && !disjoint.Disjoint && disjoint.Frequency > 0) {
                    double ms = static_cast<double>(t1 - t0) * 1000.0 / static_cast<double>(disjoint.Frequency);
                    samples.push_back(ms);
                }
            }
            if (samples.empty()) return -1.0;
            std::sort(samples.begin(), samples.end());
            return samples[samples.size() / 2];
        };

        // Measure steady-state cached frames vs uncached bake-every-frame
        double cachedMedianMs = measureBatch(10, 60, false);
        double bakeMedianMs   = measureBatch(3,  15, true);

        wchar_t buf[256]{};
        swprintf_s(buf, L"KoiPond GPU Bench (%ux%u, floor=%d, mood=%d): steady_cached=%.3f ms | bake_frame=%.3f ms",
                   outW, outH, m_floorStyle, m_mood, cachedMedianMs, bakeMedianMs);
        Logger::Info(buf);
    }

    SceneDescriptor m_desc{};

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    uint32_t m_width = 1920, m_height = 1080;
    uint32_t m_sceneWidth = 1920, m_sceneHeight = 1080;
    float m_renderScale = 1.0f;
    std::wstring m_shaderDir;
    bool m_soundForceOff = false;

    int   m_mood = 0;
    int   m_floorStyle = 0;
    float m_fishDensity = 0.47f;
    float m_lilyPadDensity = 0.50f;
    float m_rainIntensity = 0.0f;
    std::atomic<bool> m_hoverRipples{false};
    bool  m_soundEnabled = false;
    float m_soundVolume = 0.60f;
    bool  m_previewSplashFeed = false;
    bool  m_benchGpu = false;

    bool     m_bedCacheDirty = true;
    uint32_t m_cachedBedW = 0;
    uint32_t m_cachedBedH = 0;
    int      m_cachedBedFloorStyle = -1;
    int      m_cachedBedMood = -1;

    ComPtr<ID3D11Texture2D> m_bedRawTex, m_bedBlurHTex, m_bedCacheTex, m_underwaterTex;
    ComPtr<ID3D11RenderTargetView> m_bedRawRtv, m_bedBlurHRtv, m_bedCacheRtv, m_underwaterRtv;
    ComPtr<ID3D11ShaderResourceView> m_bedRawSrv, m_bedBlurHSrv, m_bedCacheSrv, m_underwaterSrv;

    ComPtr<ID3D11Texture2D> m_underwaterDepthTex, m_mainDepthTex;
    ComPtr<ID3D11DepthStencilView> m_underwaterDsv, m_mainDsv;
    ComPtr<ID3D11ShaderResourceView> m_underwaterDepthSrv, m_mainDepthSrv;

    std::vector<float> m_wavePrev, m_waveCurr, m_waveNext, m_waveUpload;
    ComPtr<ID3D11Texture2D> m_rippleTex;
    ComPtr<ID3D11ShaderResourceView> m_rippleSrv;
    float m_waveAccum = 0.0f;
    float m_rainAccum = 0.0f;
    float m_simTime = 0.0f;

    ComPtr<ID3D11VertexShader> m_vsBed, m_vsKoi, m_vsWater, m_vsPad, m_vsProp, m_vsDofBlur, m_vsBedDyn;
    ComPtr<ID3D11PixelShader>  m_psBed, m_psKoi, m_psWater, m_psPad, m_psProp, m_psDofBlur, m_psBedDyn;
    ComPtr<ID3D11InputLayout>  m_ilBed, m_ilKoi, m_ilWater, m_ilPad, m_ilProp;

    ComPtr<ID3D11Buffer> m_cbFrame, m_cbObject;
    ComPtr<ID3D11RasterizerState> m_rsNoCull;
    ComPtr<ID3D11DepthStencilState> m_dssDefault, m_dssNoDepth;
    ComPtr<ID3D11BlendState> m_bsAlpha;
    ComPtr<ID3D11SamplerState> m_samplerLinear;

    GpuMesh m_bedFloorMesh, m_bouldersMesh, m_koiMesh, m_waterMesh, m_padMesh, m_lotusMesh, m_pelletMesh;

    std::vector<KoiEntity> m_kois;
    std::vector<LilyPadEntity> m_pads;
    std::vector<FoodPellet> m_pellets;
    mutable std::mutex m_padMutex;
    std::array<PadScreenCircle, MAX_PADS> m_padCircles{};
    int m_draggedPad = -1;
    float m_dragTargetX = 0.0f, m_dragTargetY = 0.0f;
    float m_dragOffX = 0.0f, m_dragOffY = 0.0f;
    float m_visHalfX = 4.2f, m_visHalfY = 2.4f;
    uint32_t m_rngState = 13379u;

    std::array<float, 16> m_vp{};
    std::array<float, 16> m_invVp{};
    float m_eye[3]{0.0f, 0.0f, 6.2f};

    StoneSplashSynth m_synth;
    WasapiAudioEngine m_audio;
};

} // namespace

std::unique_ptr<IWallpaperScene> CreateKoiPondScene() {
    return std::make_unique<KoiPondScene>();
}

} // namespace suite

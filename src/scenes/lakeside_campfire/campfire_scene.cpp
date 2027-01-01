// scenes/lakeside_campfire/campfire_scene.cpp
// Ported Lakeside Campfire under the Milky Way (v5) plugin scene for LiveWallpaperSuite:
//   - Embedded shared NASA LRO 2K Full Moon with horizontal-only desktop dragging
//     locked cleanly above all mountain peaks + slender silver lake reflection column
//   - Fast LUT + algebraic 1024x1024 PBR wet/dry river-shingle shoreline textures (8x aniso)
//   - 14 fire-ring boulders + 8 scattered wet shore rocks + 7 alligator-charred split logs
//   - 68-step 3D curl-turbulence volumetric HDR flames + 560 sparks & ash flakes + 64 smoke wisps
//   - Single-click bare lake ripple + single-click bare sky shooting star (fire-click stoke disabled)
//   - Procedural crackling campfire + hearth rumble + lapping lake water via core::WasapiAudioEngine

#include "core/d3d_utils.h"
#include "core/desktop_host.h"
#include "core/wallpaper_scene.h"
#include "core/wasapi_audio.h"
#include "resource.h"
#include "scenes/lakeside_campfire/resources.h"
#include "scenes/scene_registry.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <deque>
#include <mutex>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace suite {

namespace {

constexpr float FIRE_X = 0.0f;
constexpr float FIRE_Y = 0.225f;
constexpr float FIRE_Z = 0.0f;
constexpr float MOON_FIXED_POS_Y = 0.60f;
constexpr uint32_t MAX_SPARKS = 560;
constexpr uint32_t MAX_SMOKE  = 64;

struct alignas(16) FrameCBData {
    float viewProj[16];
    float invViewProj[16];
    float eyePosTime[4];
    float camRight[4];
    float camUp[4];
    float camForward[4];
    float resolution[4];
    float settings[4];
    float fireState[4];
    float fireExtra[4];
    float fireJitter[4];
    float moonDir[4];
    float moonScreen[4];
    float ripples[8][4];
    float meteors[3][4];
    float stonePos[14][4];
    float postParams[4];
};

struct GeoVertex {
    float pos[3];
    float norm[3];
    float data[4]; // x=matId (0=stone, 1=log, 2=ember), y=u, z=v, w=seed
};

struct FlameBoxVertex {
    float pos[3];
};

struct ParticleInstanceGpu {
    float posSize[4]; // xyz, size
    float velLife[4]; // vx, vy, vz, life01
    float extra[4];   // heat, seed, kind (0=spark, 0.5=ashFlake, 1=smoke), opacity
};

struct ParticleState {
    float pos[3]{};
    float vel[3]{};
    float age = 0.0f;
    float maxAge = 2.0f;
    float size = 0.01f;
    float heat = 1.0f;
    float seed = 0.5f;
    float opacity = 1.0f;
    float kind = 0.0f;
    bool active = false;
};

struct RippleSlot {
    float worldX = 0.0f;
    float worldZ = -4.0f;
    float startTime = -100.0f;
    float strength = 0.0f;
};

struct MeteorSlot {
    float startAz = -0.3f;
    float startElev = 0.35f;
    float startTime = -100.0f;
    float angle = -0.6f;
};

struct MoonCircle {
    float u = 0.25f;
    float v = 0.17f;
    float rU = 0.025f;
    float rV = 0.036f;
    bool valid = false;
};

inline float NextRand(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>((state >> 8) & 0x00FFFFFFu) / 16777216.0f;
}

inline float Frac(float x) { return x - std::floor(x); }

inline float Hash21Cpu(float x, float y) {
    float p3x = Frac(x * 0.1031f);
    float p3y = Frac(y * 0.1031f);
    float p3z = Frac(x * 0.1031f);
    float d = p3x * (p3y + 33.33f) + p3y * (p3z + 33.33f) + p3z * (p3x + 33.33f);
    p3x += d; p3y += d; p3z += d;
    return Frac((p3x + p3y) * p3z);
}

inline float Noise2DCpu(float x, float y) {
    float ix = std::floor(x), iy = std::floor(y);
    float fx = x - ix, fy = y - iy;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);
    float a = Hash21Cpu(ix, iy);
    float b = Hash21Cpu(ix + 1.0f, iy);
    float c = Hash21Cpu(ix, iy + 1.0f);
    float d = Hash21Cpu(ix + 1.0f, iy + 1.0f);
    return (a + (b - a) * ux) + ((c + (d - c) * ux) - (a + (b - a) * ux)) * uy;
}

// Mirrors common.hlsli ShoreEdgeZ / ShoreHeight exactly so 3D stones sit flush on gravel
inline float ShoreEdgeZCpu(float x) {
    float dx = x - 0.30f;
    float peninsula = -1.85f * std::exp(-0.105f * dx * dx);
    float leftBay   = 1.75f * Smoothstep(-0.75f, -5.8f, x);
    float rightCove = 0.55f * Smoothstep(2.4f, 8.2f, x);
    float wiggle    = 0.22f * std::sin(x * 0.72f + 0.4f) + 0.11f * std::sin(x * 1.85f - 0.9f) + 0.045f * std::cos(x * 3.7f);
    return peninsula + leftBay + rightCove + wiggle;
}

inline float ShoreHeightCpu(float x, float z) {
    float edgeZ = ShoreEdgeZCpu(x);
    float dShore = z - edgeZ;
    if (dShore <= 0.0f) return -0.05f;
    float baseH = 0.235f * (1.0f - std::exp(-dShore * 0.95f));
    float rFire = std::hypot(x - FIRE_X, z - FIRE_Z);
    float pitFlatten = Smoothstep(0.95f, 1.85f, rFire);
    float cobble = (Noise2DCpu(x * 2.8f, z * 2.8f) - 0.45f) * 0.055f * Smoothstep(0.15f, 0.85f, dShore) * pitFlatten;
    float bankRise = 0.18f * Smoothstep(1.2f, 5.5f, dShore) * (0.4f + 0.6f * Noise2DCpu(x * 0.45f, z * 0.45f));
    return baseH + cobble + bankRise;
}

void RecomputeSubmeshNormals(std::vector<GeoVertex>& verts, const std::vector<uint32_t>& indices,
                             size_t vStart, size_t iStart) {
    for (size_t i = vStart; i < verts.size(); ++i) {
        verts[i].norm[0] = verts[i].norm[1] = verts[i].norm[2] = 0.0f;
    }
    for (size_t i = iStart; i + 2 < indices.size(); i += 3) {
        auto& v0 = verts[indices[i + 0]];
        auto& v1 = verts[indices[i + 1]];
        auto& v2 = verts[indices[i + 2]];
        float e1x = v1.pos[0] - v0.pos[0], e1y = v1.pos[1] - v0.pos[1], e1z = v1.pos[2] - v0.pos[2];
        float e2x = v2.pos[0] - v0.pos[0], e2y = v2.pos[1] - v0.pos[1], e2z = v2.pos[2] - v0.pos[2];
        float nx = e1y * e2z - e1z * e2y;
        float ny = e1z * e2x - e1x * e2z;
        float nz = e1x * e2y - e1y * e2x;
        v0.norm[0] += nx; v0.norm[1] += ny; v0.norm[2] += nz;
        v1.norm[0] += nx; v1.norm[1] += ny; v1.norm[2] += nz;
        v2.norm[0] += nx; v2.norm[1] += ny; v2.norm[2] += nz;
    }
    for (size_t i = vStart; i < verts.size(); ++i) {
        Norm3(verts[i].norm[0], verts[i].norm[1], verts[i].norm[2]);
    }
}

void AppendBoulder(std::vector<GeoVertex>& verts, std::vector<uint32_t>& indices,
                   float cx, float cy, float cz, float rx, float ry, float rz,
                   float yawRad, float seed) {
    const int stacks = 18;
    const int slices = 26;
    const size_t vStart = verts.size();
    const size_t iStart = indices.size();
    const float cY = std::cos(yawRad), sY = std::sin(yawRad);

    for (int st = 0; st <= stacks; ++st) {
        float v = static_cast<float>(st) / static_cast<float>(stacks);
        float phi = v * kPi;
        float sinP = std::sin(phi), cosP = std::cos(phi);
        for (int sl = 0; sl <= slices; ++sl) {
            float u = static_cast<float>(sl) / static_cast<float>(slices);
            float theta = u * kTwoPi;
            float nx = sinP * std::cos(theta);
            float ny = cosP;
            float nz = sinP * std::sin(theta);

            float facet = 1.0f
                + 0.17f * std::sin(nx * 3.1f + seed * 5.7f) * std::cos(nz * 2.9f - seed * 3.1f)
                + 0.10f * std::sin(ny * 4.9f + nx * 3.6f + seed * 9.3f)
                + 0.06f * std::cos(nz * 7.2f - ny * 5.6f + seed * 2.4f)
                + 0.03f * std::sin((nx + nz) * 11.5f + seed * 13.1f);
            float yScale = (ny < 0.0f) ? 0.56f : 1.0f;

            float lx = nx * rx * facet;
            float ly = ny * ry * facet * yScale;
            float lz = nz * rz * facet;

            GeoVertex gv{};
            gv.pos[0] = cx + (lx * cY - lz * sY);
            gv.pos[1] = cy + ly;
            gv.pos[2] = cz + (lx * sY + lz * cY);
            gv.norm[0] = nx; gv.norm[1] = ny; gv.norm[2] = nz;
            gv.data[0] = 0.0f; gv.data[1] = u; gv.data[2] = v; gv.data[3] = seed;
            verts.push_back(gv);
        }
    }

    const uint32_t stride = static_cast<uint32_t>(slices + 1);
    for (int st = 0; st < stacks; ++st) {
        for (int sl = 0; sl < slices; ++sl) {
            uint32_t a = static_cast<uint32_t>(vStart) + st * stride + sl;
            uint32_t b = a + stride;
            indices.push_back(a);     indices.push_back(a + 1); indices.push_back(b);
            indices.push_back(a + 1); indices.push_back(b + 1); indices.push_back(b);
        }
    }
    RecomputeSubmeshNormals(verts, indices, vStart, iStart);
}

void AppendWoodLog(std::vector<GeoVertex>& verts, std::vector<uint32_t>& indices,
                   const float pA[3], const float pB[3], float rStart, float rEnd, float seed) {
    const int rings = 26;
    const int sides = 22;
    const size_t vStart = verts.size();
    const size_t iStart = indices.size();

    float ax = pB[0] - pA[0], ay = pB[1] - pA[1], az = pB[2] - pA[2];
    Norm3(ax, ay, az);
    float upx = 0.0f, upy = 1.0f, upz = 0.0f;
    if (std::fabs(ay) > 0.92f) { upx = 1.0f; upy = 0.0f; }
    float bx = upy * az - upz * ay, by = upz * ax - upx * az, bz = upx * ay - upy * ax;
    Norm3(bx, by, bz);
    float cx = ay * bz - az * by, cy = az * bx - ax * bz, cz = ax * by - ay * bx;
    Norm3(cx, cy, cz);

    for (int ri = 0; ri <= rings; ++ri) {
        float t = static_cast<float>(ri) / static_cast<float>(rings);
        float bend = std::sin(t * kPi) * 0.036f * std::sin(seed * 7.3f);
        float px = pA[0] + (pB[0] - pA[0]) * t + bx * bend;
        float py = pA[1] + (pB[1] - pA[1]) * t + by * bend;
        float pz = pA[2] + (pB[2] - pA[2]) * t + bz * bend;
        float baseR = rStart + (rEnd - rStart) * t;
        float dp = (t - 0.65f) / 0.25f;
        float burnPinch = 1.0f - 0.14f * std::exp(-dp * dp);

        for (int si = 0; si <= sides; ++si) {
            float u = static_cast<float>(si) / static_cast<float>(sides);
            float ang = u * kTwoPi;
            float ca = std::cos(ang), sa = std::sin(ang);

            float splitFlat = 1.0f - 0.16f * std::max(0.0f, std::cos(ang - seed * 2.1f));
            float bark = splitFlat * burnPinch * (1.0f
                + 0.09f * std::sin(ang * 3.0f + t * 2.4f + seed * 4.1f)
                + 0.07f * std::cos(ang * 8.0f - t * 6.5f + seed * 11.2f)
                + 0.04f * std::sin(ang * 14.0f + t * 14.0f + seed * 5.9f));
            float r = baseR * bark;

            float rx = (bx * ca + cx * sa) * r;
            float ry = (by * ca + cy * sa) * r;
            float rz = (bz * ca + cz * sa) * r;
            float endJit = (ri == 0 || ri == rings) ? (0.018f * std::sin(ang * 5.0f + seed * 3.3f)) : 0.0f;

            GeoVertex gv{};
            gv.pos[0] = px + rx + ax * endJit;
            gv.pos[1] = py + ry + ay * endJit;
            gv.pos[2] = pz + rz + az * endJit;
            gv.norm[0] = rx; gv.norm[1] = ry; gv.norm[2] = rz;
            gv.data[0] = 1.0f; gv.data[1] = t; gv.data[2] = ang; gv.data[3] = seed;
            verts.push_back(gv);
        }
    }

    const uint32_t stride = static_cast<uint32_t>(sides + 1);
    for (int ri = 0; ri < rings; ++ri) {
        for (int si = 0; si < sides; ++si) {
            uint32_t a = static_cast<uint32_t>(vStart) + ri * stride + si;
            uint32_t b = a + stride;
            indices.push_back(a);     indices.push_back(b);     indices.push_back(a + 1);
            indices.push_back(a + 1); indices.push_back(b);     indices.push_back(b + 1);
        }
    }

    auto addCap = [&](int ringIdx, const float centerP[3], bool flip) {
        uint32_t cIdx = static_cast<uint32_t>(verts.size());
        GeoVertex cv{};
        cv.pos[0] = centerP[0]; cv.pos[1] = centerP[1]; cv.pos[2] = centerP[2];
        cv.norm[0] = flip ? -ax : ax; cv.norm[1] = flip ? -ay : ay; cv.norm[2] = flip ? -az : az;
        cv.data[0] = 1.0f; cv.data[1] = flip ? 0.0f : 1.0f; cv.data[2] = 0.0f; cv.data[3] = seed;
        verts.push_back(cv);
        uint32_t ringStart = static_cast<uint32_t>(vStart) + ringIdx * stride;
        for (int si = 0; si < sides; ++si) {
            if (flip) {
                indices.push_back(cIdx); indices.push_back(ringStart + si); indices.push_back(ringStart + si + 1);
            } else {
                indices.push_back(cIdx); indices.push_back(ringStart + si + 1); indices.push_back(ringStart + si);
            }
        }
    };
    addCap(0, pA, true);
    addCap(rings, pB, false);
    RecomputeSubmeshNormals(verts, indices, vStart, iStart);
}

void AppendEmberBed(std::vector<GeoVertex>& verts, std::vector<uint32_t>& indices) {
    const int rings = 14;
    const int slices = 36;
    const float maxR = 0.96f;
    const size_t vStart = verts.size();
    const size_t iStart = indices.size();

    for (int ri = 0; ri <= rings; ++ri) {
        float rf = static_cast<float>(ri) / static_cast<float>(rings);
        float r = rf * maxR;
        for (int si = 0; si <= slices; ++si) {
            float u = static_cast<float>(si) / static_cast<float>(slices);
            float ang = u * kTwoPi;
            float x = FIRE_X + std::cos(ang) * r;
            float z = FIRE_Z + std::sin(ang) * r;
            float groundH = ShoreHeightCpu(x, z);
            float dome = 0.145f * std::pow(std::max(0.0f, 1.0f - rf * rf), 1.25f);
            float lumps = 0.026f * (Noise2DCpu(x * 7.5f + 2.1f, z * 7.5f - 1.4f) - 0.35f) * (1.0f - rf * 0.6f);
            float y = groundH + dome + lumps - 0.015f * rf;

            GeoVertex gv{};
            gv.pos[0] = x; gv.pos[1] = y; gv.pos[2] = z;
            gv.norm[0] = 0.0f; gv.norm[1] = 1.0f; gv.norm[2] = 0.0f;
            gv.data[0] = 2.0f; gv.data[1] = rf; gv.data[2] = ang; gv.data[3] = 0.5f;
            verts.push_back(gv);
        }
    }

    const uint32_t stride = static_cast<uint32_t>(slices + 1);
    for (int ri = 0; ri < rings; ++ri) {
        for (int si = 0; si < slices; ++si) {
            uint32_t a = static_cast<uint32_t>(vStart) + ri * stride + si;
            uint32_t b = a + stride;
            indices.push_back(a);     indices.push_back(a + 1); indices.push_back(b);
            indices.push_back(a + 1); indices.push_back(b + 1); indices.push_back(b);
        }
    }
    RecomputeSubmeshNormals(verts, indices, vStart, iStart);
}

// =========================================================================
// Procedural Campfire + Lapping Lake Water DSP Synth (plugged into WasapiAudioEngine)
// =========================================================================
struct CampfireSynth {
    struct CrackleVoice {
        bool active = false;
        float age = 0.0f, maxAge = 0.03f, freq = 2200.0f, decay = 180.0f, amp = 0.3f;
        float panL = 0.7f, panR = 0.7f, bp1 = 0.0f, bp2 = 0.0f;
        double phase = 0.0;

        void Trigger(uint32_t& rng, float pan, float intensity) {
            active = true; age = 0.0f;
            maxAge = 0.012f + NextRand(rng) * 0.028f;
            freq   = 1400.0f + NextRand(rng) * 3200.0f;
            decay  = 110.0f + NextRand(rng) * 260.0f;
            amp    = (0.14f + NextRand(rng) * 0.38f) * intensity;
            float ang = (std::clamp(pan, -0.7f, 0.7f) * 0.5f + 0.5f) * 1.5707963f;
            panL = std::cos(ang); panR = std::sin(ang);
            bp1 = bp2 = 0.0f; phase = 0.0;
        }

        void Render(uint32_t& rng, float dt, float sr, float& outL, float& outR) {
            if (!active) return;
            if (age >= maxAge) { active = false; return; }
            float white = NextRand(rng) * 2.0f - 1.0f;
            float fCut = 2.0f * std::sin(kPi * std::clamp(freq / sr, 0.005f, 0.38f));
            float hp = white - bp2 - 0.52f * bp1;
            bp1 += fCut * hp;
            bp2 += fCut * bp1;
            phase += kTwoPi * (freq * 0.65f) * dt;
            float env = (1.0f - std::exp(-age * 2400.0f)) * std::exp(-age * decay);
            float snap = (bp1 * 0.78f + static_cast<float>(std::sin(phase)) * 0.28f) * env * amp;
            outL += snap * panL; outR += snap * panR;
            age += dt;
        }
    };

    struct PlopVoice {
        bool active = false;
        float age = 0.0f, f0 = 360.0f, f1 = 820.0f, panL = 0.7f, panR = 0.7f;
        double phase = 0.0;

        void Trigger(uint32_t& rng, float pan) {
            active = true; age = 0.0f;
            f0 = 310.0f + NextRand(rng) * 110.0f;
            f1 = f0 * (2.1f + NextRand(rng) * 0.45f);
            float ang = (std::clamp(pan, -0.75f, 0.75f) * 0.5f + 0.5f) * 1.5707963f;
            panL = std::cos(ang); panR = std::sin(ang);
            phase = 0.0;
        }

        void Render(float dt, float& outL, float& outR) {
            if (!active) return;
            if (age > 0.28f) { active = false; return; }
            float instF = f0 + (f1 - f0) * (1.0f - std::exp(-age * 32.0f));
            phase += kTwoPi * instF * dt;
            float rise = std::min(1.0f, age / 0.005f);
            float env = rise * rise * std::exp(-age * 24.0f);
            float s = static_cast<float>(std::sin(phase)) * env * 0.34f;
            outL += s * panL; outR += s * panR;
            age += dt;
        }
    };

    std::atomic<float> fireIntensity{0.68f};
    std::atomic<float> lakeBreeze{0.35f};

    std::mutex plopMutex;
    std::deque<float> pendingPlops;

    uint32_t rng = 0x7A4B91D3u;
    float rumbleLp1 = 0.0f, rumbleLp2 = 0.0f;
    float flameLp1 = 0.0f, flameLp2 = 0.0f;
    float lakeLpL = 0.0f, lakeLpR = 0.0f;
    double lfoPhase = 0.0;
    float crackleCooldown = 0.05f;
    CrackleVoice crackles[10]{};
    PlopVoice plops[4]{};

    void QueuePlop(float normX) {
        std::lock_guard<std::mutex> lock(plopMutex);
        if (pendingPlops.size() < 6) pendingPlops.push_back(normX * 2.0f - 1.0f);
    }

    void Fill(float* stereoOut, uint32_t frames, uint32_t sampleRate) {
        const float sr = static_cast<float>(std::max<uint32_t>(8000, sampleRate));
        const float dt = 1.0f / sr;
        const float fire = fireIntensity.load(std::memory_order_relaxed);
        const float breeze = lakeBreeze.load(std::memory_order_relaxed);

        {
            std::lock_guard<std::mutex> lock(plopMutex);
            while (!pendingPlops.empty()) {
                float pan = pendingPlops.front();
                pendingPlops.pop_front();
                for (auto& pv : plops) {
                    if (!pv.active) { pv.Trigger(rng, pan); break; }
                }
            }
        }

        const float aRumble = 1.0f - std::exp(-kTwoPi * 95.0f * dt);
        const float aFlame  = 1.0f - std::exp(-kTwoPi * 420.0f * dt);
        const float aLake   = 1.0f - std::exp(-kTwoPi * (260.0f + 220.0f * breeze) * dt);

        for (uint32_t i = 0; i < frames; ++i) {
            lfoPhase += dt;
            float w1 = NextRand(rng) * 2.0f - 1.0f;
            float w2 = NextRand(rng) * 2.0f - 1.0f;

            // Warm hearth low rumble
            rumbleLp1 += aRumble * (w1 - rumbleLp1);
            rumbleLp2 += aRumble * (rumbleLp1 - rumbleLp2);
            float hearthMod = 0.72f + 0.28f * static_cast<float>(std::sin(lfoPhase * 2.3) * std::cos(lfoPhase * 1.1));
            float rumble = rumbleLp2 * (0.28f + 0.34f * fire) * hearthMod;

            // Soft roaring flame whoosh
            flameLp1 += aFlame * (w2 - flameLp1);
            flameLp2 += aFlame * (flameLp1 - flameLp2);
            float whoosh = (flameLp1 - flameLp2) * (0.14f + 0.20f * fire + 0.10f * breeze);

            // Faint gentle lapping alpine lake water (slightly panned left toward open lake)
            float lapEnv = 0.40f + 0.60f * std::pow(0.5f + 0.5f * static_cast<float>(std::sin(lfoPhase * (0.85 + 0.55 * breeze))), 2.2f);
            lakeLpL += aLake * ((NextRand(rng) * 2.0f - 1.0f) - lakeLpL);
            lakeLpR += aLake * ((NextRand(rng) * 2.0f - 1.0f) - lakeLpR);
            float lakeAmt = (0.045f + 0.085f * breeze) * lapEnv;

            // Random organic wood pops & crackles (anchored around lower-right campfire)
            crackleCooldown -= dt;
            if (crackleCooldown <= 0.0f) {
                float rate = 3.5f + 11.0f * fire;
                crackleCooldown = (0.15f + NextRand(rng) * 1.85f) / rate;
                for (auto& cv : crackles) {
                    if (!cv.active) {
                        cv.Trigger(rng, 0.18f + (NextRand(rng) - 0.5f) * 0.42f, 0.45f + 0.65f * fire);
                        break;
                    }
                }
            }

            float outL = rumble * 0.85f + whoosh * 0.72f + lakeLpL * lakeAmt * 1.15f;
            float outR = rumble * 1.05f + whoosh * 0.96f + lakeLpR * lakeAmt * 0.75f;

            for (auto& cv : crackles) cv.Render(rng, dt, sr, outL, outR);
            for (auto& pv : plops)    pv.Render(dt, outL, outR);

            stereoOut[i * 2 + 0] = std::tanh(outL * 0.85f);
            stereoOut[i * 2 + 1] = std::tanh(outR * 0.85f);
        }
    }
};

// =========================================================================
// LakesideCampfireScene Implementation
// =========================================================================
class LakesideCampfireScene final : public IWallpaperScene {
public:
    LakesideCampfireScene() { BuildDescriptor(); }
    ~LakesideCampfireScene() override { Shutdown(); }

    const SceneDescriptor& Descriptor() const override { return m_desc; }

    bool Init(const SceneInitContext& ctx, const SceneParams& initialParams) override {
        auto t0 = std::chrono::steady_clock::now();
        m_device = ctx.device;
        m_context = ctx.context;
        m_width = std::max<uint32_t>(1, ctx.width);
        m_height = std::max<uint32_t>(1, ctx.height);
        m_renderScale = std::clamp(ctx.renderScale, 0.25f, 1.0f);
        m_taskbarBottomFrac = std::clamp(ctx.taskbarBottomFrac, 0.0f, 0.14f);
        m_shaderDir = ctx.shaderDir;
        m_assetDir = ctx.assetDir;
        m_soundForceOff = ctx.soundForceOff;

        m_simTime = 0.0f;
        m_nextAmbientMeteorTime = 8.5f;
        ReadParams(initialParams);

        if (!CreateStatesAndBuffers()) return false;
        if (!CreateOffscreenTargets()) return false;
        if (!LoadShaders(false)) return false;
        if (!LoadMoonTexture()) return false;
        if (!CreateFireNoise3DTexture()) return false;
        if (!GenerateShorePbrTextures()) return false;
        if (!BuildCampfireMeshes()) return false;
        InitParticles();
        m_staticCacheValid = false;
        RefreshCachedGeometryState(m_width, m_height);

        m_audio.Start([this](float* buf, uint32_t frames, uint32_t sr) {
            m_synth.Fill(buf, frames, sr);
        });
        ApplyParams(initialParams, false);

        auto t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        wchar_t logBuf[160]{};
        swprintf_s(logBuf, L"LakesideCampfireScene::Init total=%.1fms (%ux%u)", ms, m_width, m_height);
        Logger::Info(logBuf);
        return true;
    }

    bool Resize(uint32_t width, uint32_t height, float taskbarBottomFrac, float /*taskbarOffsetNdc*/) override {
        m_taskbarBottomFrac = std::clamp(taskbarBottomFrac, 0.0f, 0.14f);
        if (width == 0 || height == 0) return true;
        m_width = width;
        m_height = height;
        if (!CreateOffscreenTargets()) return false;
        m_staticCacheValid = false;
        RefreshCachedGeometryState(m_width, m_height);
        return true;
    }

    bool ReloadShaders() override {
        m_staticCacheValid = false;
        return LoadShaders(true);
    }

    void ApplyParams(const SceneParams& params, bool audioSystemPaused) override {
        ReadParams(params);
        m_synth.fireIntensity.store(m_fireIntensity, std::memory_order_relaxed);
        m_synth.lakeBreeze.store(m_lakeBreeze, std::memory_order_relaxed);
        m_audio.SetVolume(m_soundVolume);
        m_audio.SetSystemPaused(audioSystemPaused);
        m_audio.SetEnabled(!m_soundForceOff && m_soundEnabled);
        RefreshCachedGeometryState(m_width, m_height);
    }

    void OnReset(SceneParams& params) override {
        params = MakeDefaultParams(m_desc);
        ReadParams(params);
        RefreshCachedGeometryState(m_width, m_height);
    }

    void SetAudioSystemPaused(bool paused) override {
        m_audio.SetSystemPaused(paused);
    }

    bool IsAudioAutoMuted() const override {
        return m_audio.IsAutoMuted();
    }

    bool HitTestSwallowDrag(float u, float v, int screenW, int screenH) const override {
        std::lock_guard<std::mutex> lock(m_moonMutex);
        if (!m_moonCircle.valid || screenW <= 0 || screenH <= 0) return false;
        float minRU = 44.0f / static_cast<float>(screenW);
        float minRV = 44.0f / static_cast<float>(screenH);
        float rU = std::max(m_moonCircle.rU * 1.25f, minRU);
        float rV = std::max(m_moonCircle.rV * 1.25f, minRV);
        float dx = (u - m_moonCircle.u) / rU;
        float dy = (v - m_moonCircle.v) / rV;
        return (dx * dx + dy * dy) <= 1.0f;
    }

    void OnDesktopInput(const DesktopInputEvent& ev, SceneParams& params, bool& outParamsDirty) override {
        if (ev.type == DesktopInputType::DragStart || ev.type == DesktopInputType::DragMove) {
            SetMoonHorizontalFromU(ev.u);
            params.Set("MoonPosX", m_moonPosX);
            RefreshCachedGeometryState(m_width, m_height);
        } else if (ev.type == DesktopInputType::DragEnd) {
            if (ev.screenW > 0 && (ev.u > 0.0f || ev.v > 0.0f)) {
                SetMoonHorizontalFromU(ev.u);
            }
            params.Set("MoonPosX", m_moonPosX);
            RefreshCachedGeometryState(m_width, m_height);
            outParamsDirty = true;
        } else if (ev.type == DesktopInputType::Click) {
            // 1. Clicking campfire itself does nothing (and avoids hidden lake ripples behind flames)
            float du = (ev.u - m_fireScreenUV[0]) / std::max(0.03f, m_fireHitRadiusUV[0]);
            float dv = (ev.v - (m_fireScreenUV[1] - m_fireHitRadiusUV[1] * 0.25f)) / std::max(0.04f, m_fireHitRadiusUV[1] * 1.15f);
            if (du * du + dv * dv <= 1.0f) return;

            float origin[3]{}, dir[3]{};
            UnprojectRay(ev.u, ev.v, origin, dir);

            // 2. Click on Bare Lake -> expanding water ripple + soft plop
            if (dir[1] < -0.008f) {
                float t = -origin[1] / dir[1];
                if (t > 1.0f && t < 85.0f) {
                    float wx = origin[0] + dir[0] * t;
                    float wz = origin[2] + dir[2] * t;
                    if (wz < ShoreEdgeZCpu(wx) - 0.15f) {
                        TriggerLakeRippleAtWorld(wx, wz, 1.05f);
                        if (m_audio.IsEnabled()) m_synth.QueuePlop(ev.u);
                    }
                }
                return;
            }

            // 3. Single-click on Bare Sky -> shooting star!
            if (dir[1] > 0.065f) {
                TriggerMeteor(ev.u, ev.v);
            }
        }
    }

    void HandlePreviewArgs(const std::vector<std::wstring>& args, SceneParams& params) override {
        for (const auto& raw : args) {
            std::wstring a = raw;
            std::transform(a.begin(), a.end(), a.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (a.rfind(L"--mood=", 0) == 0) {
                std::wstring v = a.substr(7);
                if (v == L"milkyway" || v == L"mw")       params.Set("SkyMood", 0.0f);
                else if (v == L"moonlit" || v == L"moon") params.Set("SkyMood", 1.0f);
                else if (v == L"aurora")                  params.Set("SkyMood", 2.0f);
            } else if (a.rfind(L"--moon-x=", 0) == 0) {
                params.Set("MoonPosX", std::clamp(static_cast<float>(_wtof(a.substr(9).c_str())), -1.0f, 1.0f));
            } else if (a.rfind(L"--fire=", 0) == 0) {
                params.Set("FireIntensity", Clamp01(static_cast<float>(_wtof(a.substr(7).c_str()))));
            } else if (a.rfind(L"--stars=", 0) == 0) {
                params.Set("StarMilkyWay", Clamp01(static_cast<float>(_wtof(a.substr(8).c_str()))));
            } else if (a.rfind(L"--breeze=", 0) == 0) {
                params.Set("LakeBreeze", Clamp01(static_cast<float>(_wtof(a.substr(9).c_str()))));
            } else if (a == L"--ripple") {
                m_previewRipple = true;
            } else if (a == L"--meteor") {
                m_previewMeteor = true;
            }
        }
    }

    void StepSimulation(float dtSec) override {
        if (m_previewRipple && m_simTime >= 3.0f) {
            TriggerLakeRippleAtWorld(-2.4f, -4.6f, 1.25f);
            m_previewRipple = false;
        }
        if (m_previewMeteor && m_simTime >= 4.0f) {
            TriggerMeteor(0.28f, 0.16f);
            m_previewMeteor = false;
        }
        UpdateSimulation(dtSec);
    }

    void UpdateAndRender(ID3D11RenderTargetView* backBufferRtv,
                         uint32_t outW, uint32_t outH,
                         float dtSec, float /*elapsedSec*/) override {
        if (!m_context || !backBufferRtv || !m_vsBackdrop) return;
        StepSimulation(dtSec);
        RenderScenePasses(backBufferRtv, outW, outH);
    }

    void Shutdown() override {
        m_audio.Shutdown();
        m_noise3DSrv.Reset();          m_noise3DTex.Reset();
        m_shoreNormalAoSrv.Reset();    m_shoreNormalAoTex.Reset();
        m_shoreAlbedoRoughSrv.Reset(); m_shoreAlbedoRoughTex.Reset();
        m_moonSrv.Reset();             m_moonTex.Reset();
        m_flameBoxMesh.Reset();
        m_campfireGeoMesh.Reset();
        m_samplerLinearWrap.Reset();   m_samplerAnisoWrap.Reset(); m_samplerLinear.Reset();
        m_bsAdditive.Reset();          m_bsPremul.Reset();        m_bsAlpha.Reset();
        m_dssNoDepth.Reset();          m_dssDepthDefault.Reset(); m_dssDepthAlwaysWrite.Reset();
        m_rsNoCull.Reset();            m_rsCullFront.Reset();     m_rsCullBack.Reset();
        m_smokeInstVb.Reset();         m_sparkInstVb.Reset();
        m_cbFrame.Reset();
        m_ilParticles.Reset();         m_ilFlames.Reset();        m_ilGeo.Reset();
        m_psComposite.Reset();         m_psBlur.Reset();          m_psBrightPass.Reset();
        m_psSmoke.Reset();             m_psSparks.Reset();
        m_psFlamesComp.Reset();        m_psFlames.Reset();        m_psGeo.Reset();
        m_psBakeRefl.Reset();          m_psBakeBackdrop.Reset();  m_psBackdrop.Reset();
        m_vsPost.Reset();              m_vsParticles.Reset();     m_vsFlames.Reset();
        m_vsGeo.Reset();               m_vsBackdrop.Reset();
        m_flameHalfSrv.Reset();        m_flameHalfRtv.Reset();    m_flameHalfTex.Reset();
        m_reflEnvSrv.Reset();          m_reflEnvRtv.Reset();      m_reflEnvTex.Reset();
        m_staticDepthSrv.Reset();      m_staticDsv.Reset();       m_staticDepthTex.Reset();
        m_cacheSrv2.Reset();           m_cacheRtv2.Reset();       m_cacheTex2.Reset();
        m_cacheSrv1.Reset();           m_cacheRtv1.Reset();       m_cacheTex1.Reset();
        m_cacheSrv0.Reset();           m_cacheRtv0.Reset();       m_cacheTex0.Reset();
        m_bloomSrvB.Reset();           m_bloomRtvB.Reset();       m_bloomTexB.Reset();
        m_bloomSrvA.Reset();           m_bloomRtvA.Reset();       m_bloomTexA.Reset();
        m_sceneDepthSrv.Reset();       m_sceneDsv.Reset();        m_sceneDepthTex.Reset();
        m_sceneHdrSrv.Reset();         m_sceneHdrRtv.Reset();     m_sceneHdrTex.Reset();
        m_staticCacheValid = false;
        m_device = nullptr;
        m_context = nullptr;
    }

private:
    void BuildDescriptor() {
        m_desc.id = SceneId::LakesideCampfire;
        m_desc.key = "lakeside_campfire";
        m_desc.shortLabel = L"Campfire";
        m_desc.displayName = L"Lakeside Campfire";
        m_desc.interactionHint = L"Click lake: ripple • sky: meteor • Drag Moon";

        m_desc.controls = {
            ControlSpec::MakePillGroup("SkyMood", L"", 0, {
                {L"Milky Way",    true, 0.54f, 0.68f, 1.00f},
                {L"Moonlit",      true, 0.88f, 0.92f, 1.00f},
                {L"Faint Aurora", true, 0.24f, 0.94f, 0.66f},
            }, 0),
            ControlSpec::MakeSlider("FireIntensity", L"Fire Intensity",   0.68f, false, 0),
            ControlSpec::MakeSlider("StarMilkyWay",  L"Star / Milky Way", 0.78f, false, 0),
            ControlSpec::MakeSlider("LakeBreeze",    L"Lake Breeze",      0.35f, false, 0, "",
                [](float v, const SceneParams&) -> std::wstring {
                    if (v < 0.02f) return L"Still";
                    wchar_t b[16]{}; swprintf_s(b, L"%d%%", static_cast<int>(std::lround(v * 100.0f)));
                    return b;
                }),
            ControlSpec::MakeToggle("CampfireSound", L"Campfire Sound", false,
                L"On • crackling fire, warm rumble & lake water",
                L"Off • silent lakeside night",
                L"Auto-muted • another app is playing audio",
                1, true),
            ControlSpec::MakeSlider("SoundVolume", L"Volume", 0.55f, false, 1, "CampfireSound"),
        };

        m_desc.hiddenKeys = {
            {"MoonPosX", -0.52f},
        };
    }

    void ReadParams(const SceneParams& p) {
        m_skyMood       = std::clamp(p.GetInt("SkyMood", 0), 0, 2);
        m_fireIntensity = Clamp01(p.Get("FireIntensity", 0.68f));
        m_starMilkyWay  = Clamp01(p.Get("StarMilkyWay", 0.78f));
        m_lakeBreeze    = Clamp01(p.Get("LakeBreeze", 0.35f));
        m_moonPosX      = std::clamp(p.Get("MoonPosX", -0.52f), -1.0f, 1.0f);
        m_soundEnabled  = p.GetBool("CampfireSound", false);
        m_soundVolume   = Clamp01(p.Get("SoundVolume", 0.55f));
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
        if (!makeInstVb(MAX_SPARKS, m_sparkInstVb)) return false;
        if (!makeInstVb(MAX_SMOKE,  m_smokeInstVb)) return false;

        D3D11_RASTERIZER_DESC rsd{};
        rsd.FillMode = D3D11_FILL_SOLID;
        rsd.CullMode = D3D11_CULL_BACK;
        rsd.FrontCounterClockwise = TRUE;
        rsd.DepthClipEnable = TRUE;
        if (FAILED(m_device->CreateRasterizerState(&rsd, &m_rsCullBack))) return false;
        rsd.CullMode = D3D11_CULL_FRONT;
        if (FAILED(m_device->CreateRasterizerState(&rsd, &m_rsCullFront))) return false;
        rsd.CullMode = D3D11_CULL_NONE;
        if (FAILED(m_device->CreateRasterizerState(&rsd, &m_rsNoCull))) return false;

        D3D11_DEPTH_STENCIL_DESC dsd{};
        dsd.DepthEnable = TRUE;
        dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        if (FAILED(m_device->CreateDepthStencilState(&dsd, &m_dssDepthAlwaysWrite))) return false;
        dsd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(m_device->CreateDepthStencilState(&dsd, &m_dssDepthDefault))) return false;
        dsd.DepthEnable = FALSE;
        dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        if (FAILED(m_device->CreateDepthStencilState(&dsd, &m_dssNoDepth))) return false;

        D3D11_BLEND_DESC bsd{};
        bsd.RenderTarget[0].BlendEnable = TRUE;
        bsd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bsd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bsd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bsd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bsd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bsd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(m_device->CreateBlendState(&bsd, &m_bsAlpha))) return false;

        bsd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        if (FAILED(m_device->CreateBlendState(&bsd, &m_bsPremul))) return false;

        bsd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bsd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        if (FAILED(m_device->CreateBlendState(&bsd, &m_bsAdditive))) return false;

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(m_device->CreateSamplerState(&sd, &m_samplerLinear))) return false;

        D3D11_SAMPLER_DESC asd{};
        asd.Filter = D3D11_FILTER_ANISOTROPIC;
        asd.MaxAnisotropy = 8;
        asd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        asd.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        asd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        asd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(m_device->CreateSamplerState(&asd, &m_samplerAnisoWrap))) return false;

        D3D11_SAMPLER_DESC wsd{};
        wsd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        wsd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        wsd.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        wsd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        wsd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(m_device->CreateSamplerState(&wsd, &m_samplerLinearWrap))) return false;
        return true;
    }

    bool CreateOffscreenTargets() {
        m_sceneHdrSrv.Reset();   m_sceneHdrRtv.Reset();   m_sceneHdrTex.Reset();
        m_sceneDepthSrv.Reset(); m_sceneDsv.Reset();      m_sceneDepthTex.Reset();
        m_bloomSrvA.Reset();     m_bloomRtvA.Reset();     m_bloomTexA.Reset();
        m_bloomSrvB.Reset();     m_bloomRtvB.Reset();     m_bloomTexB.Reset();
        m_cacheSrv0.Reset();     m_cacheRtv0.Reset();     m_cacheTex0.Reset();
        m_cacheSrv1.Reset();     m_cacheRtv1.Reset();     m_cacheTex1.Reset();
        m_cacheSrv2.Reset();     m_cacheRtv2.Reset();     m_cacheTex2.Reset();
        m_staticDepthSrv.Reset(); m_staticDsv.Reset();    m_staticDepthTex.Reset();
        m_reflEnvSrv.Reset();    m_reflEnvRtv.Reset();    m_reflEnvTex.Reset();
        m_flameHalfSrv.Reset();  m_flameHalfRtv.Reset();  m_flameHalfTex.Reset();

        m_sceneWidth  = std::max<uint32_t>(64, static_cast<uint32_t>(std::lround(m_width  * m_renderScale)));
        m_sceneHeight = std::max<uint32_t>(64, static_cast<uint32_t>(std::lround(m_height * m_renderScale)));
        m_bloomWidth  = std::max<uint32_t>(32, m_sceneWidth / 2);
        m_bloomHeight = std::max<uint32_t>(32, m_sceneHeight / 2);

        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_sceneHdrTex, m_sceneHdrRtv, m_sceneHdrSrv)) return false;
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_bloomTexA, m_bloomRtvA, m_bloomSrvA)) return false;
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_bloomTexB, m_bloomRtvB, m_bloomSrvB)) return false;
        if (!CreateDepthTarget(m_device, m_sceneWidth, m_sceneHeight, m_sceneDepthTex, m_sceneDsv, m_sceneDepthSrv)) return false;

        // 3-MRT + Depth static backdrop cache + panoramic reflection LUT + half-res flame volume
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_cacheTex0, m_cacheRtv0, m_cacheSrv0)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_cacheTex1, m_cacheRtv1, m_cacheSrv1)) return false;
        if (!CreateHdrTarget(m_device, m_sceneWidth, m_sceneHeight, m_cacheTex2, m_cacheRtv2, m_cacheSrv2)) return false;
        if (!CreateDepthTarget(m_device, m_sceneWidth, m_sceneHeight, m_staticDepthTex, m_staticDsv, m_staticDepthSrv)) return false;
        if (!CreateHdrTarget(m_device, 1024, 256, m_reflEnvTex, m_reflEnvRtv, m_reflEnvSrv)) return false;
        if (!CreateHdrTarget(m_device, m_bloomWidth, m_bloomHeight, m_flameHalfTex, m_flameHalfRtv, m_flameHalfSrv)) return false;

        m_staticCacheValid = false;
        return true;
    }

    bool LoadShaders(bool forceLiveRecompile) {
        auto p = [&](const wchar_t* name) { return m_shaderDir + L"\\" + name; };
        constexpr int kCommon = IDR_CAMPFIRE_HLSL_COMMON;

        ShaderBytes vsGeoBytes, vsFlmBytes, vsPartBytes;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_VS_BACKDROP,     p(L"backdrop.hlsl"),     IDR_CAMPFIRE_HLSL_BACKDROP,  kCommon, "backdrop.hlsl",     "VSBackdrop",        m_vsBackdrop)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_BACKDROP,     p(L"backdrop.hlsl"),     IDR_CAMPFIRE_HLSL_BACKDROP,  kCommon, "backdrop.hlsl",     "PSBackdrop",        m_psBackdrop)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_BAKE_BACKDROP,p(L"backdrop.hlsl"),     IDR_CAMPFIRE_HLSL_BACKDROP,  kCommon, "backdrop.hlsl",     "PSBakeBackdrop",    m_psBakeBackdrop)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_BAKE_REFL,    p(L"backdrop.hlsl"),     IDR_CAMPFIRE_HLSL_BACKDROP,  kCommon, "backdrop.hlsl",     "PSBakeReflEnv",     m_psBakeRefl)) return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_VS_GEO,          p(L"campfire_geo.hlsl"), IDR_CAMPFIRE_HLSL_GEO,       kCommon, "campfire_geo.hlsl", "VSCampfireGeo",     m_vsGeo, &vsGeoBytes)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_GEO,          p(L"campfire_geo.hlsl"), IDR_CAMPFIRE_HLSL_GEO,       kCommon, "campfire_geo.hlsl", "PSCampfireGeo",     m_psGeo)) return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_VS_FLAMES,       p(L"flames.hlsl"),       IDR_CAMPFIRE_HLSL_FLAMES,    kCommon, "flames.hlsl",       "VSFlames",          m_vsFlames, &vsFlmBytes)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_FLAMES,       p(L"flames.hlsl"),       IDR_CAMPFIRE_HLSL_FLAMES,    kCommon, "flames.hlsl",       "PSFlames",          m_psFlames)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_FLAMES_COMP,  p(L"flames.hlsl"),       IDR_CAMPFIRE_HLSL_FLAMES,    kCommon, "flames.hlsl",       "PSFlamesComposite", m_psFlamesComp)) return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_VS_PARTICLES,    p(L"particles.hlsl"),    IDR_CAMPFIRE_HLSL_PARTICLES, kCommon, "particles.hlsl",    "VSParticles",       m_vsParticles, &vsPartBytes)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_SPARKS,       p(L"particles.hlsl"),    IDR_CAMPFIRE_HLSL_PARTICLES, kCommon, "particles.hlsl",    "PSSparks",          m_psSparks)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_SMOKE,        p(L"particles.hlsl"),    IDR_CAMPFIRE_HLSL_PARTICLES, kCommon, "particles.hlsl",    "PSSmoke",           m_psSmoke)) return false;
        if (!CreateVSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_VS_POST,         p(L"post.hlsl"),         IDR_CAMPFIRE_HLSL_POST,      kCommon, "post.hlsl",         "VSPost",            m_vsPost)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_BRIGHTPASS,   p(L"post.hlsl"),         IDR_CAMPFIRE_HLSL_POST,      kCommon, "post.hlsl",         "PSBrightPass",      m_psBrightPass)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_BLUR,         p(L"post.hlsl"),         IDR_CAMPFIRE_HLSL_POST,      kCommon, "post.hlsl",         "PSBlur",            m_psBlur)) return false;
        if (!CreatePSFromCsoOrHlsl(m_device, forceLiveRecompile, IDR_CAMPFIRE_CSO_PS_COMPOSITE,    p(L"post.hlsl"),         IDR_CAMPFIRE_HLSL_POST,      kCommon, "post.hlsl",         "PSComposite",       m_psComposite)) return false;

        D3D11_INPUT_ELEMENT_DESC geoLayout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(m_device->CreateInputLayout(geoLayout, 3, vsGeoBytes.ptr, vsGeoBytes.size, &m_ilGeo))) return false;

        D3D11_INPUT_ELEMENT_DESC flmLayout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(m_device->CreateInputLayout(flmLayout, 1, vsFlmBytes.ptr, vsFlmBytes.size, &m_ilFlames))) return false;

        D3D11_INPUT_ELEMENT_DESC partLayout[] = {
            {"INST", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,  D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"INST", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"INST", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        };
        if (FAILED(m_device->CreateInputLayout(partLayout, 3, vsPartBytes.ptr, vsPartBytes.size, &m_ilParticles))) return false;
        return true;
    }

    bool LoadMoonTexture() {
        m_moonSrv.Reset(); m_moonTex.Reset();
        std::wstring diskPath = m_assetDir + L"\\moon_nasa.jpg";
        uint32_t w = 0, h = 0;
        std::vector<uint8_t> rgba;
        if (!LoadImageRgba8FromResourceOrFile(diskPath, IDR_ASSET_MOON_NASA_JPG, w, h, rgba)) {
            w = 64; h = 32;
            rgba.assign(static_cast<size_t>(w) * h * 4, 210);
        }
        return CreateMipmappedTextureRGBA8(m_device, m_context, w, h, rgba.data(), m_moonTex, m_moonSrv);
    }

    // Pre-bakes a tileable 64x64x64 RGBA8 3D volume (rgb = divergence-free curl vector, a = periodic smooth scalar noise)
    // Used by flames.hlsl & campfire_geo.hlsl to replace 12-40 ALU Noise3D calls with single hardware trilinear taps!
    bool CreateFireNoise3DTexture() {
        m_noise3DSrv.Reset();
        m_noise3DTex.Reset();

        constexpr int N = 64;
        constexpr int PER = 8; // 8 periodic lattice cells across 64 texels (p * 0.125 matches original Noise3D!)
        constexpr int PMASK = PER - 1;
        constexpr int NMASK = N - 1;

        auto latticeHash = [](int x, int y, int z, uint32_t seed) -> float {
            uint32_t h = static_cast<uint32_t>(x & PMASK) * 374761393u
                       + static_cast<uint32_t>(y & PMASK) * 668265263u
                       + static_cast<uint32_t>(z & PMASK) * 2147483647u
                       + seed * 1597334677u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= (h >> 16);
            return static_cast<float>(h & 0xFFFFu) * (1.0f / 65535.0f);
        };

        auto evalPeriodic3D = [&](float fx, float fy, float fz, uint32_t seed) -> float {
            int ix = static_cast<int>(std::floor(fx));
            int iy = static_cast<int>(std::floor(fy));
            int iz = static_cast<int>(std::floor(fz));
            float tx = fx - static_cast<float>(ix);
            float ty = fy - static_cast<float>(iy);
            float tz = fz - static_cast<float>(iz);
            float ux = tx * tx * (3.0f - 2.0f * tx);
            float uy = ty * ty * (3.0f - 2.0f * ty);
            float uz = tz * tz * (3.0f - 2.0f * tz);

            auto s = [&](int dx, int dy, int dz) { return latticeHash(ix + dx, iy + dy, iz + dz, seed); };
            float nx00 = s(0,0,0) + (s(1,0,0) - s(0,0,0)) * ux;
            float nx10 = s(0,1,0) + (s(1,1,0) - s(0,1,0)) * ux;
            float nx01 = s(0,0,1) + (s(1,0,1) - s(0,0,1)) * ux;
            float nx11 = s(0,1,1) + (s(1,1,1) - s(0,1,1)) * ux;
            float nxy0 = nx00 + (nx10 - nx00) * uy;
            float nxy1 = nx01 + (nx11 - nx01) * uy;
            return nxy0 + (nxy1 - nxy0) * uz;
        };

        std::vector<float> potX(N * N * N), potY(N * N * N), potZ(N * N * N), scal(N * N * N);
        const float step = static_cast<float>(PER) / static_cast<float>(N);
        for (int z = 0; z < N; ++z) {
            float fz = z * step;
            for (int y = 0; y < N; ++y) {
                float fy = y * step;
                int row = (z * N + y) * N;
                for (int x = 0; x < N; ++x) {
                    float fx = x * step;
                    int idx = row + x;
                    potX[idx] = evalPeriodic3D(fx, fy, fz, 11u);
                    potY[idx] = evalPeriodic3D(fx, fy, fz, 29u);
                    potZ[idx] = evalPeriodic3D(fx, fy, fz, 53u);
                    scal[idx] = evalPeriodic3D(fx, fy, fz, 97u);
                }
            }
        }

        auto at = [&](const std::vector<float>& f, int x, int y, int z) -> float {
            return f[((z & NMASK) * N + (y & NMASK)) * N + (x & NMASK)];
        };
        auto toU8 = [](float v) -> uint8_t {
            return static_cast<uint8_t>(Clamp01(v) * 255.0f + 0.5f);
        };

        std::vector<uint8_t> voxels(static_cast<size_t>(N) * N * N * 4);
        for (int z = 0; z < N; ++z) {
            for (int y = 0; y < N; ++y) {
                for (int x = 0; x < N; ++x) {
                    // Finite-difference curl of smooth 3D vector potential (matches original EvalFireCurl amplitude!)
                    float dPz_dy = at(potZ, x, y + 1, z) - at(potZ, x, y - 1, z);
                    float dPy_dz = at(potY, x, y, z + 1) - at(potY, x, y, z - 1);
                    float dPx_dz = at(potX, x, y, z + 1) - at(potX, x, y, z - 1);
                    float dPz_dx = at(potZ, x + 1, y, z) - at(potZ, x - 1, y, z);
                    float dPy_dx = at(potY, x + 1, y, z) - at(potY, x - 1, y, z);
                    float dPx_dy = at(potX, x, y + 1, z) - at(potX, x, y - 1, z);

                    float cx = (dPz_dy - dPy_dz) * 1.45f;
                    float cy = (dPx_dz - dPz_dx) * 1.45f;
                    float cz = (dPy_dx - dPx_dy) * 1.45f;

                    size_t o = (static_cast<size_t>(z * N + y) * N + x) * 4;
                    voxels[o + 0] = toU8(cx * 0.5f + 0.5f);
                    voxels[o + 1] = toU8(cy * 0.5f + 0.5f);
                    voxels[o + 2] = toU8(cz * 0.5f + 0.5f);
                    voxels[o + 3] = toU8(scal[(z * N + y) * N + x]);
                }
            }
        }

        D3D11_TEXTURE3D_DESC td{};
        td.Width = N;
        td.Height = N;
        td.Depth = N;
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem = voxels.data();
        init.SysMemPitch = N * 4;
        init.SysMemSlicePitch = N * N * 4;

        if (FAILED(m_device->CreateTexture3D(&td, &init, &m_noise3DTex))) return false;
        return SUCCEEDED(m_device->CreateShaderResourceView(m_noise3DTex.Get(), nullptr, &m_noise3DSrv));
    }

    bool GenerateShorePbrTextures() {
        m_shoreAlbedoRoughSrv.Reset(); m_shoreAlbedoRoughTex.Reset();
        m_shoreNormalAoSrv.Reset();    m_shoreNormalAoTex.Reset();

        constexpr int S = 1024;
        constexpr int MASK = S - 1;
        std::vector<float> height(S * S, 0.0f);
        std::vector<float> albR(S * S, 0.0f);
        std::vector<float> albG(S * S, 0.0f);
        std::vector<float> albB(S * S, 0.0f);
        std::vector<float> rough(S * S, 0.85f);

        uint32_t rng = 0x91E4B27Du;

        std::array<float, S> sin3U{}, cos2V{}, sin7{};
        for (int i = 0; i < S; ++i) {
            float f = static_cast<float>(i) / static_cast<float>(S);
            sin3U[i] = std::sin(f * kTwoPi * 3.0f + 0.4f);
            cos2V[i] = std::cos(f * kTwoPi * 2.0f - 0.8f);
            sin7[i]  = std::sin(f * kTwoPi * 7.0f);
        }
        for (int y = 0; y < S; ++y) {
            const float cv = 0.025f * cos2V[y];
            const int row = y * S;
            for (int x = 0; x < S; ++x) {
                float g1 = NextRand(rng) * 0.032f;
                float wave = sin3U[x] * cv + 0.015f * sin7[(x + y) & MASK];
                int idx = row + x;
                height[idx] = 0.04f + g1 + wave;
                albR[idx]   = 0.034f + g1 * 0.65f;
                albG[idx]   = 0.033f + g1 * 0.62f;
                albB[idx]   = 0.036f + g1 * 0.64f;
                rough[idx]  = 0.90f;
            }
        }

        auto fastPixelHash = [](int x, int y) -> float {
            uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= (h >> 16);
            return static_cast<float>(h & 0xFFFFu) * (1.0f / 65535.0f);
        };

        auto stampStones = [&](int count, float rMin, float rMax, float hScale, float baseLift) {
            for (int i = 0; i < count; ++i) {
                float cx = NextRand(rng) * static_cast<float>(S);
                float cy = NextRand(rng) * static_cast<float>(S);
                float rx = rMin + NextRand(rng) * (rMax - rMin);
                float ry = rx * (0.58f + NextRand(rng) * 0.42f);
                float invRx = 1.0f / rx, invRy = 1.0f / ry;
                float ang = NextRand(rng) * kTwoPi;
                float ca = std::cos(ang), sa = std::sin(ang);

                float pal = NextRand(rng);
                float sr, sg, sb, sRough;
                if (pal < 0.34f) {
                    float v = 0.024f + NextRand(rng) * 0.032f;
                    sr = v * 0.94f; sg = v * 0.98f; sb = v * 1.12f;
                    sRough = 0.42f + NextRand(rng) * 0.28f;
                } else if (pal < 0.68f) {
                    float v = 0.052f + NextRand(rng) * 0.048f;
                    sr = v * 1.14f; sg = v * 1.00f; sb = v * 0.86f;
                    sRough = 0.50f + NextRand(rng) * 0.30f;
                } else if (pal < 0.90f) {
                    float v = 0.068f + NextRand(rng) * 0.046f;
                    sr = v * 0.98f; sg = v * 1.01f; sb = v * 1.05f;
                    sRough = 0.46f + NextRand(rng) * 0.26f;
                } else {
                    float v = 0.115f + NextRand(rng) * 0.048f;
                    sr = v * 1.04f; sg = v * 1.00f; sb = v * 0.94f;
                    sRough = 0.36f + NextRand(rng) * 0.24f;
                }

                float bandFreq = 0.85f + NextRand(rng) * 1.45f;
                float bandPhase = NextRand(rng);
                float warpSign = (i & 1) ? 0.12f : -0.12f;
                float stonePeak = hScale * (0.65f + 0.55f * NextRand(rng));
                float stoneBase = baseLift * (0.4f + 0.6f * NextRand(rng));

                int radBound = static_cast<int>(std::ceil(std::max(rx, ry))) + 1;
                int ix0 = static_cast<int>(std::floor(cx)) - radBound;
                int ix1 = static_cast<int>(std::ceil(cx))  + radBound;
                int iy0 = static_cast<int>(std::floor(cy)) - radBound;
                int iy1 = static_cast<int>(std::ceil(cy))  + radBound;

                for (int py = iy0; py <= iy1; ++py) {
                    float dy = static_cast<float>(py) - cy;
                    int row = (py & MASK) * S;
                    float dySa = dy * sa, dyCa = dy * ca;
                    for (int px = ix0; px <= ix1; ++px) {
                        float dx = static_cast<float>(px) - cx;
                        float lx = (dx * ca + dySa) * invRx;
                        float ly = (-dx * sa + dyCa) * invRy;
                        float d2 = lx * lx + ly * ly + warpSign * lx * ly * (lx - ly);
                        if (d2 >= 1.0f) continue;

                        float dome = std::sqrt(1.0f - d2);
                        float hNew = stoneBase + dome * stonePeak;
                        int idx = row + (px & MASK);
                        if (hNew > height[idx]) {
                            float vp = lx * bandFreq + ly * 0.55f + bandPhase;
                            float vf = vp - std::floor(vp);
                            float vein = 0.86f + 0.28f * (1.0f - std::fabs(vf * 2.0f - 1.0f));
                            float grain = 0.90f + 0.20f * fastPixelHash(px, py);
                            float edgeDark = 0.72f + 0.28f * std::min(1.0f, dome * 2.85f);
                            float shade = vein * grain * edgeDark;
                            height[idx] = hNew;
                            albR[idx] = sr * shade; albG[idx] = sg * shade; albB[idx] = sb * shade;
                            rough[idx] = sRough;
                        }
                    }
                }
            }
        };

        stampStones(3800,  3.2f,  8.5f, 0.16f, 0.04f);
        stampStones( 840,  9.0f, 22.0f, 0.34f, 0.12f);
        stampStones( 145, 21.0f, 38.0f, 0.52f, 0.20f);

        for (int i = 0; i < 95; ++i) {
            float x0 = NextRand(rng) * static_cast<float>(S);
            float y0 = NextRand(rng) * static_cast<float>(S);
            float ang = NextRand(rng) * kTwoPi;
            float len = 14.0f + NextRand(rng) * 32.0f;
            float thick = 1.1f + NextRand(rng) * 1.6f;
            int steps = static_cast<int>(len * 1.5f);
            for (int s = 0; s <= steps; ++s) {
                float t = static_cast<float>(s) / static_cast<float>(std::max(1, steps));
                float curve = std::sin(t * kPi) * 2.5f * ((i & 1) ? 1.0f : -1.0f);
                float tx = x0 + std::cos(ang) * (t * len) - std::sin(ang) * curve;
                float ty = y0 + std::sin(ang) * (t * len) + std::cos(ang) * curve;
                int r = static_cast<int>(std::ceil(thick));
                for (int oy = -r; oy <= r; ++oy) {
                    for (int ox = -r; ox <= r; ++ox) {
                        if (ox * ox + oy * oy > thick * thick) continue;
                        int idx = ((static_cast<int>(ty) + oy) & MASK) * S + ((static_cast<int>(tx) + ox) & MASK);
                        height[idx] += 0.045f;
                        albR[idx] = 0.036f; albG[idx] = 0.025f; albB[idx] = 0.017f;
                        rough[idx] = 0.88f;
                    }
                }
            }
        }

        std::vector<uint8_t> rgbaAlbRough(S * S * 4);
        std::vector<uint8_t> rgbaNrmAo(S * S * 4);
        auto sampleH = [&](int x, int y) -> float { return height[((y & MASK) * S) + (x & MASK)]; };
        auto toU8 = [](float v) -> uint8_t { return static_cast<uint8_t>(Clamp01(v) * 255.0f + 0.5f); };

        for (int y = 0; y < S; ++y) {
            for (int x = 0; x < S; ++x) {
                int idx = y * S + x;
                float hC = height[idx];
                float gx = (sampleH(x + 1, y - 1) + 2.0f * sampleH(x + 1, y) + sampleH(x + 1, y + 1))
                         - (sampleH(x - 1, y - 1) + 2.0f * sampleH(x - 1, y) + sampleH(x - 1, y + 1));
                float gz = (sampleH(x - 1, y + 1) + 2.0f * sampleH(x, y + 1) + sampleH(x + 1, y + 1))
                         - (sampleH(x - 1, y - 1) + 2.0f * sampleH(x, y - 1) + sampleH(x + 1, y - 1));
                float nx = -gx * 1.65f, nz = -gz * 1.65f, ny = 1.0f;
                Norm3(nx, ny, nz);

                float ringAvg = 0.0f;
                const int offs[8][2] = { {3,0},{-3,0},{0,3},{0,-3},{7,5},{-7,5},{7,-5},{-7,-5} };
                for (int k = 0; k < 8; ++k) ringAvg += std::max(0.0f, sampleH(x + offs[k][0], y + offs[k][1]) - hC);
                float ao = 0.22f + 0.78f * Clamp01(1.0f - ringAvg * 0.58f);

                size_t o = static_cast<size_t>(idx) * 4;
                rgbaAlbRough[o + 0] = toU8(albR[idx]);
                rgbaAlbRough[o + 1] = toU8(albG[idx]);
                rgbaAlbRough[o + 2] = toU8(albB[idx]);
                rgbaAlbRough[o + 3] = toU8(rough[idx]);

                rgbaNrmAo[o + 0] = toU8(nx * 0.5f + 0.5f);
                rgbaNrmAo[o + 1] = toU8(nz * 0.5f + 0.5f);
                rgbaNrmAo[o + 2] = toU8(ny);
                rgbaNrmAo[o + 3] = toU8(ao);
            }
        }

        if (!CreateMipmappedTextureRGBA8(m_device, m_context, S, S, rgbaAlbRough.data(), m_shoreAlbedoRoughTex, m_shoreAlbedoRoughSrv)) return false;
        if (!CreateMipmappedTextureRGBA8(m_device, m_context, S, S, rgbaNrmAo.data(), m_shoreNormalAoTex, m_shoreNormalAoSrv)) return false;
        return true;
    }

    bool BuildCampfireMeshes() {
        std::vector<GeoVertex> verts;
        std::vector<uint32_t> indices;
        uint32_t rng = 0x3C81A45Du;

        AppendEmberBed(verts, indices);

        for (int i = 0; i < 14; ++i) {
            float baseAng = (static_cast<float>(i) / 14.0f) * kTwoPi + 0.14f;
            float ang = baseAng + (NextRand(rng) - 0.5f) * 0.14f;
            float ringR = 1.07f + (NextRand(rng) - 0.5f) * 0.18f;
            float frontFactor = Smoothstep(-0.3f, 0.95f, std::sin(ang));
            float rx = 0.23f + NextRand(rng) * 0.11f;
            float ry = (0.15f + NextRand(rng) * 0.08f) * (1.0f - 0.28f * frontFactor);
            float rz = 0.20f + NextRand(rng) * 0.10f;
            float sx = FIRE_X + std::cos(ang) * ringR;
            float sz = FIRE_Z + std::sin(ang) * ringR;
            float sy = ShoreHeightCpu(sx, sz) + ry * 0.36f;

            AppendBoulder(verts, indices, sx, sy, sz, rx, ry, rz, ang + 0.5f * NextRand(rng), 1.0f + i * 1.73f);
            m_stonePosData[i * 4 + 0] = sx;
            m_stonePosData[i * 4 + 1] = sy;
            m_stonePosData[i * 4 + 2] = sz;
            m_stonePosData[i * 4 + 3] = 0.5f * (rx + rz);
        }

        struct ShoreRockSpec { float x, zOff, rx, ry, rz, yaw, seed; };
        const ShoreRockSpec shoreRocks[8] = {
            { -2.65f,  0.22f, 0.32f, 0.16f, 0.24f, 0.42f, 31.4f },
            { -2.20f,  0.48f, 0.18f, 0.10f, 0.16f, 1.85f, 37.2f },
            { -3.85f,  0.30f, 0.42f, 0.21f, 0.32f, 2.30f, 43.8f },
            { -1.78f, -0.05f, 0.22f, 0.11f, 0.18f, 0.95f, 49.1f },
            {  2.28f,  0.18f, 0.36f, 0.18f, 0.28f, 1.12f, 55.6f },
            {  2.78f,  0.45f, 0.24f, 0.12f, 0.20f, 2.74f, 61.3f },
            {  3.75f,  0.25f, 0.46f, 0.22f, 0.34f, 0.65f, 67.9f },
            {  1.68f,  1.25f, 0.20f, 0.10f, 0.16f, 1.40f, 73.5f },
        };
        for (const auto& sr : shoreRocks) {
            float sz = ShoreEdgeZCpu(sr.x) + sr.zOff;
            float gy = std::max(0.01f, ShoreHeightCpu(sr.x, sz));
            AppendBoulder(verts, indices, sr.x, gy + sr.ry * 0.28f, sz, sr.rx, sr.ry, sr.rz, sr.yaw, sr.seed);
        }

        auto addLog = [&](float ax, float ay, float az, float bx, float by, float bz, float r0, float r1, float seed) {
            float pA[3] = { FIRE_X + ax, FIRE_Y + ay, FIRE_Z + az };
            float pB[3] = { FIRE_X + bx, FIRE_Y + by, FIRE_Z + bz };
            AppendWoodLog(verts, indices, pA, pB, r0, r1, seed);
        };
        addLog(-0.72f, 0.05f,  0.30f,  0.68f, 0.11f, -0.24f, 0.102f, 0.088f,  2.1f);
        addLog(-0.58f, 0.07f, -0.44f,  0.64f, 0.08f,  0.38f, 0.098f, 0.084f,  4.7f);
        addLog(-0.84f, 0.04f, -0.06f,  0.22f, 0.64f,  0.08f, 0.096f, 0.068f,  7.3f);
        addLog( 0.80f, 0.04f, -0.18f, -0.18f, 0.68f,  0.14f, 0.092f, 0.066f,  9.8f);
        addLog( 0.16f, 0.05f, -0.82f, -0.06f, 0.72f,  0.12f, 0.088f, 0.062f, 12.4f);
        addLog(-0.46f, 0.04f,  0.66f,  0.26f, 0.52f, -0.18f, 0.082f, 0.060f, 15.1f);
        addLog( 0.58f, 0.05f,  0.54f, -0.24f, 0.56f, -0.14f, 0.084f, 0.062f, 18.6f);

        if (!UploadGpuMesh(m_device, verts, indices, m_campfireGeoMesh)) return false;

        const float bx = 1.60f, by0 = FIRE_Y - 0.15f, by1 = FIRE_Y + 3.05f, bz = 1.60f;
        std::vector<FlameBoxVertex> boxVerts = {
            {{FIRE_X - bx, by0, FIRE_Z - bz}}, {{FIRE_X + bx, by0, FIRE_Z - bz}},
            {{FIRE_X + bx, by1, FIRE_Z - bz}}, {{FIRE_X - bx, by1, FIRE_Z - bz}},
            {{FIRE_X - bx, by0, FIRE_Z + bz}}, {{FIRE_X + bx, by0, FIRE_Z + bz}},
            {{FIRE_X + bx, by1, FIRE_Z + bz}}, {{FIRE_X - bx, by1, FIRE_Z + bz}},
        };
        std::vector<uint32_t> boxIdx = {
            0, 2, 1,  0, 3, 2,  4, 5, 6,  4, 6, 7,
            0, 4, 7,  0, 7, 3,  1, 2, 6,  1, 6, 5,
            3, 7, 6,  3, 6, 2,  0, 1, 5,  0, 5, 4
        };
        return UploadGpuMesh(m_device, boxVerts, boxIdx, m_flameBoxMesh);
    }

    void InitParticles() {
        m_sparks.resize(MAX_SPARKS);
        m_smoke.resize(MAX_SMOKE);
        for (uint32_t i = 0; i < MAX_SPARKS; ++i) {
            SpawnSpark(m_sparks[i]);
            if (i < 410) {
                float ageFrac = NextRand(m_rngState);
                m_sparks[i].age = ageFrac * m_sparks[i].maxAge;
                m_sparks[i].pos[1] += ageFrac * 3.2f;
                m_sparks[i].pos[0] += ageFrac * (0.6f + 1.1f * m_lakeBreeze);
            } else {
                m_sparks[i].active = false;
            }
        }
        for (uint32_t i = 0; i < MAX_SMOKE; ++i) {
            SpawnSmoke(m_smoke[i], static_cast<float>(i) / static_cast<float>(MAX_SMOKE));
        }
    }

    void SpawnSpark(ParticleState& p) {
        float ang = NextRand(m_rngState) * kTwoPi;
        float rad = std::sqrt(NextRand(m_rngState)) * 0.48f;
        p.pos[0] = FIRE_X + std::cos(ang) * rad;
        p.pos[1] = FIRE_Y + 0.16f + NextRand(m_rngState) * 0.44f;
        p.pos[2] = FIRE_Z + std::sin(ang) * rad;

        bool isAsh = (NextRand(m_rngState) < 0.24f);
        float upSpeed = (0.72f + NextRand(m_rngState) * 0.95f) * (isAsh ? 0.68f : 1.0f) * (0.72f + 0.55f * m_fireIntensity);
        p.vel[0] = std::cos(ang) * 0.34f * (0.4f + NextRand(m_rngState)) + 0.24f * m_lakeBreeze;
        p.vel[1] = upSpeed;
        p.vel[2] = std::sin(ang) * 0.34f * (0.4f + NextRand(m_rngState));
        p.age = 0.0f;
        p.maxAge = (isAsh ? 3.8f : 2.8f) + NextRand(m_rngState) * 3.4f;
        p.size = isAsh ? (0.0095f + NextRand(m_rngState) * 0.0085f) : (0.0046f + NextRand(m_rngState) * 0.0060f);
        p.heat = 0.72f + NextRand(m_rngState) * 0.28f;
        p.seed = NextRand(m_rngState);
        p.opacity = isAsh ? (0.65f + NextRand(m_rngState) * 0.35f) : (0.75f + NextRand(m_rngState) * 0.35f);
        p.kind = isAsh ? 0.5f : 0.0f;
        p.active = true;
    }

    void SpawnSmoke(ParticleState& p, float initialAgeFrac) {
        float ang = NextRand(m_rngState) * kTwoPi;
        float rad = NextRand(m_rngState) * 0.36f;
        p.pos[0] = FIRE_X + std::cos(ang) * rad;
        p.pos[1] = FIRE_Y + 1.00f + NextRand(m_rngState) * 0.45f;
        p.pos[2] = FIRE_Z + std::sin(ang) * rad;
        p.vel[0] = 0.14f + 0.55f * m_lakeBreeze + (NextRand(m_rngState) - 0.5f) * 0.12f;
        p.vel[1] = 0.42f + NextRand(m_rngState) * 0.28f;
        p.vel[2] = (NextRand(m_rngState) - 0.5f) * 0.14f;
        p.maxAge = 4.5f + NextRand(m_rngState) * 3.5f;
        p.age = initialAgeFrac * p.maxAge;
        p.pos[0] += p.vel[0] * p.age;
        p.pos[1] += p.vel[1] * p.age;
        p.pos[2] += p.vel[2] * p.age;
        p.size = 0.38f + NextRand(m_rngState) * 0.25f;
        p.heat = 0.5f;
        p.seed = NextRand(m_rngState);
        p.opacity = 0.080f + NextRand(m_rngState) * 0.050f;
        p.kind = 1.0f;
        p.active = true;
    }

    void ComputeCamera(uint32_t w, uint32_t h,
                       std::array<float, 16>& outVp, std::array<float, 16>& outInvVp,
                       float outEye[3], float outRight[3], float outUp[3], float outFwd[3],
                       float& outAspect, float& outTanHalfFov) const {
        outAspect = static_cast<float>(std::max<uint32_t>(1, w)) / static_cast<float>(std::max<uint32_t>(1, h));
        float portraitT  = Smoothstep(1.35f, 0.58f, outAspect);
        float ultrawideT = Smoothstep(2.05f, 3.55f, outAspect);

        float eyeX = -1.10f * (1.0f - portraitT) - 0.15f * ultrawideT;
        float eyeY = 1.62f + 0.44f * portraitT - 0.05f * ultrawideT;
        float eyeZ = 5.65f + 1.85f * portraitT - 0.15f * ultrawideT;

        float fovDeg = 46.0f + 8.5f * portraitT - 2.5f * ultrawideT;
        float fovRad = fovDeg * kDeg2Rad;
        outTanHalfFov = std::tan(fovRad * 0.5f);
        float basePitch = 0.012f + 0.018f * portraitT - m_taskbarBottomFrac * 0.85f;

        outEye[0] = eyeX; outEye[1] = eyeY; outEye[2] = eyeZ;
        float target[3] = { eyeX + 0.04f * (1.0f - portraitT), eyeY + std::tan(basePitch) * 12.0f, eyeZ - 12.0f };
        float worldUp[3] = { 0.0f, 1.0f, 0.0f };

        auto view = MatLookAtRH(outEye, target, worldUp, outRight, outUp, outFwd);
        auto proj = MatPerspectiveRH_ZO(fovRad, outAspect, 0.15f, 320.0f);
        outVp = MatMul(proj, view);
        outInvVp = MatInvert(outVp);
    }

    void ComputeMoonScreenAndDir(uint32_t w, uint32_t h, const std::array<float, 16>& invVp,
                                 float& outU, float& outV, float& outRadUV, float outDir[3]) const {
        float aspect = static_cast<float>(std::max<uint32_t>(1, w)) / static_cast<float>(std::max<uint32_t>(1, h));
        float aspectScale = 0.78f + 0.22f * Smoothstep(0.55f, 1.65f, aspect);
        outRadUV = 0.036f * aspectScale;

        float radU = outRadUV / std::max(0.25f, aspect);
        float uMargin = std::max(radU * 2.1f, 0.06f);
        float uHalfSpan = std::max(0.10f, 0.5f - uMargin);
        float vTop = std::max(outRadUV * 2.0f + 0.02f, 0.095f);
        float vBot = 0.285f;

        outU = std::clamp(0.5f + std::clamp(m_moonPosX, -1.0f, 1.0f) * uHalfSpan, uMargin, 1.0f - uMargin);
        outV = vBot + (vTop - vBot) * MOON_FIXED_POS_Y;

        float ndcX = outU * 2.0f - 1.0f;
        float ndcY = 1.0f - outV * 2.0f;
        auto unproj = [&](float ndcZ, float outP[3]) {
            float x = invVp[0]*ndcX + invVp[4]*ndcY + invVp[8]*ndcZ  + invVp[12];
            float y = invVp[1]*ndcX + invVp[5]*ndcY + invVp[9]*ndcZ  + invVp[13];
            float z = invVp[2]*ndcX + invVp[6]*ndcY + invVp[10]*ndcZ + invVp[14];
            float cw = invVp[3]*ndcX + invVp[7]*ndcY + invVp[11]*ndcZ + invVp[15];
            if (std::fabs(cw) > 1e-6f) { outP[0] = x / cw; outP[1] = y / cw; outP[2] = z / cw; }
        };
        float p0[3]{}, p1[3]{};
        unproj(0.0f, p0);
        unproj(1.0f, p1);
        outDir[0] = p1[0] - p0[0]; outDir[1] = p1[1] - p0[1]; outDir[2] = p1[2] - p0[2];
        Norm3(outDir[0], outDir[1], outDir[2]);
    }

    void SetMoonHorizontalFromU(float normU) {
        float aspect = static_cast<float>(std::max<uint32_t>(1, m_width)) / static_cast<float>(std::max<uint32_t>(1, m_height));
        float aspectScale = 0.78f + 0.22f * Smoothstep(0.55f, 1.65f, aspect);
        float radUV = 0.036f * aspectScale;
        float radU = radUV / std::max(0.25f, aspect);
        float uMargin = std::max(radU * 2.1f, 0.06f);
        float uHalfSpan = std::max(0.10f, 0.5f - uMargin);
        m_moonPosX = std::clamp((normU - 0.5f) / uHalfSpan, -1.0f, 1.0f);
    }

    void RefreshCachedGeometryState(uint32_t w, uint32_t h) {
        std::array<float, 16> vp{}, invVp{};
        float eye[3]{}, camR[3]{}, camU[3]{}, camF[3]{};
        float aspect = 1.777f, tanHalf = 0.42f;
        ComputeCamera(w, h, vp, invVp, eye, camR, camU, camF, aspect, tanHalf);

        float fu = 0.62f, fv = 0.78f;
        if (ProjectPoint(vp, FIRE_X, FIRE_Y + 0.30f, FIRE_Z, fu, fv)) {
            m_fireScreenUV[0] = fu;
            m_fireScreenUV[1] = fv;
            float fuEdge = fu + 0.10f, fvEdge = fv;
            if (ProjectPoint(vp, FIRE_X + 1.35f, FIRE_Y + 0.30f, FIRE_Z, fuEdge, fvEdge)) {
                m_fireHitRadiusUV[0] = std::clamp(std::fabs(fuEdge - fu), 0.06f, 0.30f);
            }
            float fuTop = fu, fvTop = fv - 0.14f;
            if (ProjectPoint(vp, FIRE_X, FIRE_Y + 1.45f, FIRE_Z, fuTop, fvTop)) {
                m_fireHitRadiusUV[1] = std::clamp(std::fabs(fv - fvTop), 0.08f, 0.28f);
            }
        }

        float moonU = 0.26f, moonV = 0.17f, moonRadUV = 0.036f;
        float moonDir[3]{};
        ComputeMoonScreenAndDir(w, h, invVp, moonU, moonV, moonRadUV, moonDir);
        std::lock_guard<std::mutex> lock(m_moonMutex);
        m_moonCircle.valid = (m_skyMood == 1);
        m_moonCircle.u = moonU;
        m_moonCircle.v = moonV;
        m_moonCircle.rU = moonRadUV / std::max(0.25f, aspect);
        m_moonCircle.rV = moonRadUV;
    }

    void UnprojectRay(float normU, float normV, float outOrigin[3], float outDir[3]) const {
        std::array<float, 16> vp{}, invVp{};
        float eye[3]{}, r[3]{}, u[3]{}, f[3]{};
        float asp = 1.0f, tanH = 0.5f;
        ComputeCamera(m_width, m_height, vp, invVp, eye, r, u, f, asp, tanH);

        float ndcX = normU * 2.0f - 1.0f;
        float ndcY = 1.0f - normV * 2.0f;
        auto unproj = [&](float ndcZ, float outP[3]) {
            float x = invVp[0]*ndcX + invVp[4]*ndcY + invVp[8]*ndcZ  + invVp[12];
            float y = invVp[1]*ndcX + invVp[5]*ndcY + invVp[9]*ndcZ  + invVp[13];
            float z = invVp[2]*ndcX + invVp[6]*ndcY + invVp[10]*ndcZ + invVp[14];
            float cw = invVp[3]*ndcX + invVp[7]*ndcY + invVp[11]*ndcZ + invVp[15];
            if (std::fabs(cw) > 1e-6f) { outP[0] = x / cw; outP[1] = y / cw; outP[2] = z / cw; }
        };
        float p0[3]{}, p1[3]{};
        unproj(0.0f, p0);
        unproj(1.0f, p1);
        outOrigin[0] = eye[0]; outOrigin[1] = eye[1]; outOrigin[2] = eye[2];
        outDir[0] = p1[0] - p0[0]; outDir[1] = p1[1] - p0[1]; outDir[2] = p1[2] - p0[2];
        Norm3(outDir[0], outDir[1], outDir[2]);
    }

    void TriggerLakeRippleAtWorld(float worldX, float worldZ, float strength) {
        auto& slot = m_ripples[m_nextRippleIdx];
        m_nextRippleIdx = (m_nextRippleIdx + 1) % 8;
        slot.worldX = worldX;
        slot.worldZ = worldZ;
        slot.startTime = m_simTime;
        slot.strength = std::clamp(strength, 0.25f, 1.5f);
    }

    void TriggerMeteor(float normU, float normV) {
        float origin[3]{}, dir[3]{};
        UnprojectRay(normU, normV, origin, dir);
        if (dir[1] < 0.04f) { dir[1] = 0.24f; Norm3(dir[0], dir[1], dir[2]); }
        float az = std::atan2(dir[0], -dir[2]);
        float elev = std::asin(std::clamp(dir[1], 0.06f, 0.85f));
        auto& slot = m_meteors[m_nextMeteorIdx];
        m_nextMeteorIdx = (m_nextMeteorIdx + 1) % 3;
        slot.startAz = az;
        slot.startElev = elev;
        slot.startTime = m_simTime;
        slot.angle = (az > 0.0f) ? (-2.55f + (NextRand(m_rngState) - 0.5f) * 0.25f)
                                 : (-0.52f + (NextRand(m_rngState) - 0.5f) * 0.25f);
    }

    void UpdateSimulation(float dtSec) {
        m_simTime += dtSec;
        const float t = m_simTime;

        float f1 = std::sin(t * 7.4f) * 0.07f + std::sin(t * 13.7f + 1.4f) * 0.05f;
        float f2 = std::cos(t * 21.3f - 0.8f) * 0.03f + std::sin(t * 3.1f) * 0.06f;
        m_fireFlicker = std::max(0.45f, 1.0f + (f1 + f2) * (0.85f + 0.55f * m_lakeBreeze));

        m_fireJitter[0] = 0.08f * std::sin(t * 6.3f) + 0.05f * std::cos(t * 11.9f) + 0.12f * m_lakeBreeze;
        m_fireJitter[1] = 0.07f * std::sin(t * 9.1f + 0.5f);
        m_fireJitter[2] = 0.06f * std::cos(t * 7.8f + 1.2f);

        if (t >= m_nextAmbientMeteorTime) {
            auto& slot = m_meteors[m_nextMeteorIdx];
            m_nextMeteorIdx = (m_nextMeteorIdx + 1) % 3;
            slot.startAz = -0.65f + NextRand(m_rngState) * 1.25f;
            slot.startElev = 0.24f + NextRand(m_rngState) * 0.26f;
            slot.startTime = t;
            slot.angle = -0.35f - NextRand(m_rngState) * 0.45f;
            m_nextAmbientMeteorTime = t + 14.0f + NextRand(m_rngState) * 14.0f;
        }

        const uint32_t ambientBudget = static_cast<uint32_t>(95.0f + 315.0f * m_fireIntensity);
        const float windX = 0.16f + 0.72f * m_lakeBreeze;

        for (uint32_t i = 0; i < MAX_SPARKS; ++i) {
            auto& p = m_sparks[i];
            if (!p.active) {
                if (i < ambientBudget && NextRand(m_rngState) < dtSec * 3.8f) SpawnSpark(p);
                continue;
            }
            p.age += dtSec;
            if (p.age >= p.maxAge) {
                if (i < ambientBudget) SpawnSpark(p);
                else p.active = false;
                continue;
            }
            float swirlMul = (p.kind > 0.25f) ? 1.35f : 1.0f;
            float swirlPh = t * (2.6f + 1.8f * p.seed) + p.pos[1] * 2.4f + p.seed * kTwoPi;
            float curlX = std::cos(swirlPh) * (0.48f + 0.35f * m_lakeBreeze) * swirlMul;
            float curlZ = std::sin(swirlPh) * (0.44f + 0.28f * m_lakeBreeze) * swirlMul;
            float gust  = 0.70f + 0.30f * std::sin(t * 1.7f + p.pos[1] * 0.9f);
            p.vel[0] += (windX * gust + curlX - p.vel[0] * 0.85f) * dtSec * 1.6f;
            p.vel[1] += (0.26f * (1.0f - p.age / p.maxAge) - p.vel[1] * 0.34f) * dtSec;
            p.vel[2] += (curlZ - p.vel[2] * 0.85f) * dtSec * 1.6f;
            p.pos[0] += p.vel[0] * dtSec;
            p.pos[1] += p.vel[1] * dtSec;
            p.pos[2] += p.vel[2] * dtSec;
        }

        for (uint32_t i = 0; i < MAX_SMOKE; ++i) {
            auto& p = m_smoke[i];
            p.age += dtSec;
            if (p.age >= p.maxAge) { SpawnSmoke(p, 0.0f); continue; }
            float life = p.age / p.maxAge;
            float driftX = windX * 0.78f + 0.14f * std::sin(t * 0.9f + p.seed * kTwoPi + life * 4.0f);
            float driftZ = 0.10f * std::cos(t * 0.7f + p.seed * 11.0f + life * 3.0f);
            p.pos[0] += driftX * dtSec;
            p.pos[1] += (0.36f + 0.22f * m_fireIntensity) * (1.0f - 0.35f * life) * dtSec;
            p.pos[2] += driftZ * dtSec;
            p.size = 0.36f + life * 1.35f;
        }
    }

    void UploadParticles() {
        D3D11_MAPPED_SUBRESOURCE ms{};
        m_activeSparkCount = 0;
        if (SUCCEEDED(m_context->Map(m_sparkInstVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            auto* dst = static_cast<ParticleInstanceGpu*>(ms.pData);
            for (const auto& p : m_sparks) {
                if (!p.active) continue;
                auto& g = dst[m_activeSparkCount++];
                g.posSize[0] = p.pos[0]; g.posSize[1] = p.pos[1]; g.posSize[2] = p.pos[2]; g.posSize[3] = p.size;
                g.velLife[0] = p.vel[0]; g.velLife[1] = p.vel[1]; g.velLife[2] = p.vel[2];
                g.velLife[3] = Clamp01(p.age / std::max(0.01f, p.maxAge));
                g.extra[0] = p.heat; g.extra[1] = p.seed; g.extra[2] = p.kind; g.extra[3] = p.opacity;
            }
            m_context->Unmap(m_sparkInstVb.Get(), 0);
        }

        m_activeSmokeCount = 0;
        if (SUCCEEDED(m_context->Map(m_smokeInstVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            auto* dst = static_cast<ParticleInstanceGpu*>(ms.pData);
            for (const auto& p : m_smoke) {
                if (!p.active) continue;
                auto& g = dst[m_activeSmokeCount++];
                g.posSize[0] = p.pos[0]; g.posSize[1] = p.pos[1]; g.posSize[2] = p.pos[2]; g.posSize[3] = p.size;
                g.velLife[0] = p.vel[0]; g.velLife[1] = p.vel[1]; g.velLife[2] = p.vel[2];
                g.velLife[3] = Clamp01(p.age / std::max(0.01f, p.maxAge));
                g.extra[0] = p.heat; g.extra[1] = p.seed; g.extra[2] = p.kind; g.extra[3] = p.opacity;
            }
            m_context->Unmap(m_smokeInstVb.Get(), 0);
        }
    }

    void RenderScenePasses(ID3D11RenderTargetView* targetRtv, uint32_t outW, uint32_t outH) {
        std::array<float, 16> vp{}, invVp{};
        float eye[3]{}, camR[3]{}, camU[3]{}, camF[3]{};
        float aspect = 1.777f, tanHalfFov = 0.42f;
        ComputeCamera(outW, outH, vp, invVp, eye, camR, camU, camF, aspect, tanHalfFov);

        float moonU = 0.26f, moonV = 0.17f, moonRadUV = 0.036f;
        float moonDir[3]{ -0.35f, 0.30f, -0.88f };
        ComputeMoonScreenAndDir(outW, outH, invVp, moonU, moonV, moonRadUV, moonDir);
        bool moonActive = (m_skyMood == 1);
        {
            std::lock_guard<std::mutex> lock(m_moonMutex);
            m_moonCircle.valid = moonActive;
            m_moonCircle.u = moonU; m_moonCircle.v = moonV;
            m_moonCircle.rU = moonRadUV / std::max(0.25f, aspect);
            m_moonCircle.rV = moonRadUV;
        }

        auto updateFrameCB = [&](uint32_t resW, uint32_t resH, float blurX, float blurY, float bloomInt) {
            FrameCBData cb{};
            std::memcpy(cb.viewProj, vp.data(), sizeof(cb.viewProj));
            std::memcpy(cb.invViewProj, invVp.data(), sizeof(cb.invViewProj));
            cb.eyePosTime[0] = eye[0]; cb.eyePosTime[1] = eye[1]; cb.eyePosTime[2] = eye[2]; cb.eyePosTime[3] = m_simTime;
            cb.camRight[0]   = camR[0]; cb.camRight[1]  = camR[1]; cb.camRight[2]  = camR[2]; cb.camRight[3]  = aspect;
            cb.camUp[0]      = camU[0]; cb.camUp[1]     = camU[1]; cb.camUp[2]     = camU[2]; cb.camUp[3]     = tanHalfFov;
            cb.camForward[0] = camF[0]; cb.camForward[1]= camF[1]; cb.camForward[2]= camF[2]; cb.camForward[3]= m_taskbarBottomFrac;
            cb.resolution[0] = static_cast<float>(resW);
            cb.resolution[1] = static_cast<float>(resH);
            cb.resolution[2] = 1.0f / static_cast<float>(std::max<uint32_t>(1, resW));
            cb.resolution[3] = 1.0f / static_cast<float>(std::max<uint32_t>(1, resH));
            cb.settings[0]   = m_fireIntensity;
            cb.settings[1]   = m_starMilkyWay;
            cb.settings[2]   = m_lakeBreeze;
            cb.settings[3]   = static_cast<float>(m_skyMood);
            cb.fireState[0]  = FIRE_X; cb.fireState[1] = FIRE_Y; cb.fireState[2] = FIRE_Z; cb.fireState[3] = m_fireFlicker;
            cb.fireExtra[0]  = 0.0f; // Stoke disabled in v5
            cb.fireExtra[1]  = 1.0f;
            cb.fireExtra[2]  = m_fireScreenUV[0];
            cb.fireExtra[3]  = m_fireScreenUV[1];
            cb.fireJitter[0] = m_fireJitter[0]; cb.fireJitter[1] = m_fireJitter[1]; cb.fireJitter[2] = m_fireJitter[2];
            cb.fireJitter[3] = 0.45f + 0.55f * m_fireIntensity;
            cb.postParams[0] = blurX; cb.postParams[1] = blurY; cb.postParams[2] = bloomInt; cb.postParams[3] = static_cast<float>(m_frameCount & 1023u);
            cb.moonDir[0]    = moonDir[0]; cb.moonDir[1] = moonDir[1]; cb.moonDir[2] = moonDir[2]; cb.moonDir[3] = moonActive ? 1.0f : 0.0f;
            cb.moonScreen[0] = moonU; cb.moonScreen[1] = moonV; cb.moonScreen[2] = moonRadUV; cb.moonScreen[3] = 1.05f;
            for (int i = 0; i < 8; ++i) {
                cb.ripples[i][0] = m_ripples[i].worldX;
                cb.ripples[i][1] = m_ripples[i].worldZ;
                cb.ripples[i][2] = m_ripples[i].startTime;
                cb.ripples[i][3] = m_ripples[i].strength;
            }
            for (int i = 0; i < 3; ++i) {
                cb.meteors[i][0] = m_meteors[i].startAz;
                cb.meteors[i][1] = m_meteors[i].startElev;
                cb.meteors[i][2] = m_meteors[i].startTime;
                cb.meteors[i][3] = m_meteors[i].angle;
            }
            std::memcpy(cb.stonePos, m_stonePosData, sizeof(cb.stonePos));

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(m_context->Map(m_cbFrame.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &cb, sizeof(cb));
                m_context->Unmap(m_cbFrame.Get(), 0);
            }
        };

        ID3D11ShaderResourceView* nullSrvs[8] = {};
        ID3D11Buffer* cbs[1] = { m_cbFrame.Get() };
        ID3D11SamplerState* samps[3] = { m_samplerLinear.Get(), m_samplerAnisoWrap.Get(), m_samplerLinearWrap.Get() };

        m_context->VSSetConstantBuffers(0, 1, cbs);
        m_context->PSSetConstantBuffers(0, 1, cbs);
        m_context->PSSetSamplers(0, 3, samps);

        // Check if static backdrop + reflection LUT cache needs one-time bake
        const bool needBake = !m_staticCacheValid
            || (m_cachedMood != m_skyMood)
            || (std::fabs(m_cachedStars - m_starMilkyWay) > 1e-4f)
            || (m_skyMood == 1 && std::fabs(m_cachedMoonPosX - m_moonPosX) > 1e-4f)
            || (m_cachedSceneW != m_sceneWidth)
            || (m_cachedSceneH != m_sceneHeight)
            || (std::fabs(m_cachedTaskbar - m_taskbarBottomFrac) > 1e-4f);

        if (needBake) {
            // BAKE 1: Panoramic Reflection LUT (1024x256 RGBA16F)
            updateFrameCB(1024, 256, 0.0f, 0.0f, 0.36f);
            D3D11_VIEWPORT vpRefl{0, 0, 1024.0f, 256.0f, 0.0f, 1.0f};
            m_context->RSSetViewports(1, &vpRefl);
            ID3D11RenderTargetView* rtvRefl = m_reflEnvRtv.Get();
            m_context->OMSetRenderTargets(1, &rtvRefl, nullptr);
            m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
            m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
            m_context->RSSetState(m_rsNoCull.Get());
            m_context->IASetInputLayout(nullptr);
            m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            m_context->VSSetShader(m_vsBackdrop.Get(), nullptr, 0);
            m_context->PSSetShader(m_psBakeRefl.Get(), nullptr, 0);
            ID3D11ShaderResourceView* moonOnly[1] = { m_moonSrv.Get() };
            m_context->PSSetShaderResources(0, 1, moonOnly);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 8, nullSrvs);

            // BAKE 2: Full-Res 3-MRT + SV_Depth Static Scene & PBR Shoreline Cache
            updateFrameCB(m_sceneWidth, m_sceneHeight, 0.0f, 0.0f, 0.36f);
            D3D11_VIEWPORT vpBake{0, 0, static_cast<float>(m_sceneWidth), static_cast<float>(m_sceneHeight), 0.0f, 1.0f};
            m_context->RSSetViewports(1, &vpBake);
            ID3D11RenderTargetView* bakeRtvs[3] = { m_cacheRtv0.Get(), m_cacheRtv1.Get(), m_cacheRtv2.Get() };
            m_context->ClearDepthStencilView(m_staticDsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
            m_context->OMSetRenderTargets(3, bakeRtvs, m_staticDsv.Get());
            m_context->OMSetDepthStencilState(m_dssDepthAlwaysWrite.Get(), 0);
            m_context->PSSetShader(m_psBakeBackdrop.Get(), nullptr, 0);
            ID3D11ShaderResourceView* bakeSrvs[3] = { m_moonSrv.Get(), m_shoreAlbedoRoughSrv.Get(), m_shoreNormalAoSrv.Get() };
            m_context->PSSetShaderResources(0, 3, bakeSrvs);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 8, nullSrvs);
            ID3D11RenderTargetView* nullRtvs[3] = { nullptr, nullptr, nullptr };
            m_context->OMSetRenderTargets(3, nullRtvs, nullptr);

            m_staticCacheValid = true;
            m_cachedMood       = m_skyMood;
            m_cachedStars      = m_starMilkyWay;
            m_cachedMoonPosX   = m_moonPosX;
            m_cachedSceneW     = m_sceneWidth;
            m_cachedSceneH     = m_sceneHeight;
            m_cachedTaskbar    = m_taskbarBottomFrac;
        }

        // Copy cached static depth (shoreline/lake/sky) directly into live depth buffer (~0.008 ms!)
        m_context->CopyResource(m_sceneDepthTex.Get(), m_staticDepthTex.Get());

        D3D11_VIEWPORT vpScene{0, 0, static_cast<float>(m_sceneWidth), static_cast<float>(m_sceneHeight), 0.0f, 1.0f};
        m_context->RSSetViewports(1, &vpScene);

        // PASS 1a: Ultra-Fast Dynamic Backdrop over Cached Static Sky/Lake/Shoreline -> SceneHDR
        updateFrameCB(m_sceneWidth, m_sceneHeight, 0.0f, 0.0f, 0.36f);
        ID3D11RenderTargetView* rtvScene = m_sceneHdrRtv.Get();
        m_context->OMSetRenderTargets(1, &rtvScene, nullptr);
        m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
        m_context->RSSetState(m_rsNoCull.Get());
        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->VSSetShader(m_vsBackdrop.Get(), nullptr, 0);
        m_context->PSSetShader(m_psBackdrop.Get(), nullptr, 0);
        ID3D11ShaderResourceView* dynSrvs[5] = {
            m_cacheSrv0.Get(), m_cacheSrv1.Get(), m_cacheSrv2.Get(), m_staticDepthSrv.Get(), m_reflEnvSrv.Get()
        };
        m_context->PSSetShaderResources(3, 5, dynSrvs);
        m_context->Draw(3, 0);
        m_context->PSSetShaderResources(0, 8, nullSrvs);

        // PASS 1b: 3D Campfire Geometry (Boulders + Shore Rocks + Charred Logs + Ember Bed)
        m_context->OMSetRenderTargets(1, &rtvScene, m_sceneDsv.Get());
        m_context->OMSetDepthStencilState(m_dssDepthDefault.Get(), 0);
        m_context->RSSetState(m_rsCullBack.Get());
        m_context->IASetInputLayout(m_ilGeo.Get());
        UINT stride = m_campfireGeoMesh.stride, offset = 0;
        ID3D11Buffer* vbGeo = m_campfireGeoMesh.vb.Get();
        m_context->IASetVertexBuffers(0, 1, &vbGeo, &stride, &offset);
        m_context->IASetIndexBuffer(m_campfireGeoMesh.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        m_context->VSSetShader(m_vsGeo.Get(), nullptr, 0);
        m_context->PSSetShader(m_psGeo.Get(), nullptr, 0);
        ID3D11ShaderResourceView* geoSrvs[1] = { m_noise3DSrv.Get() };
        m_context->PSSetShaderResources(0, 1, geoSrvs);
        m_context->DrawIndexed(m_campfireGeoMesh.indexCount, 0, 0);
        m_context->PSSetShaderResources(0, 1, nullSrvs);

        // Unbind DSV so volumetric flames & particles can sample full-res hardware scene depth SRV
        m_context->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);

        // PASS 1c-1: Half-Res Volumetric 3D Curl-Turbulence HDR Flames -> m_flameHalfTex
        {
            const float clearZero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            m_context->ClearRenderTargetView(m_flameHalfRtv.Get(), clearZero);
            ID3D11RenderTargetView* rtvFlame = m_flameHalfRtv.Get();
            m_context->OMSetRenderTargets(1, &rtvFlame, nullptr);
            D3D11_VIEWPORT vpHalf{0, 0, static_cast<float>(m_bloomWidth), static_cast<float>(m_bloomHeight), 0.0f, 1.0f};
            m_context->RSSetViewports(1, &vpHalf);
            updateFrameCB(m_bloomWidth, m_bloomHeight, 0.0f, 0.0f, 0.36f);

            m_context->RSSetState(m_rsCullFront.Get());
            m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
            m_context->IASetInputLayout(m_ilFlames.Get());
            UINT flmStride = m_flameBoxMesh.stride;
            ID3D11Buffer* vbFlm = m_flameBoxMesh.vb.Get();
            m_context->IASetVertexBuffers(0, 1, &vbFlm, &flmStride, &offset);
            m_context->IASetIndexBuffer(m_flameBoxMesh.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
            m_context->VSSetShader(m_vsFlames.Get(), nullptr, 0);
            m_context->PSSetShader(m_psFlames.Get(), nullptr, 0);
            ID3D11ShaderResourceView* flmSrvs[2] = { m_sceneDepthSrv.Get(), m_noise3DSrv.Get() };
            m_context->PSSetShaderResources(0, 2, flmSrvs);
            m_context->DrawIndexed(m_flameBoxMesh.indexCount, 0, 0);
            m_context->PSSetShaderResources(0, 3, nullSrvs);

            // PASS 1c-2: Bilinear Premul Composite of Half-Res Flames onto Full-Res SceneHDR (flame box only!)
            m_context->OMSetRenderTargets(1, &rtvScene, nullptr);
            m_context->RSSetViewports(1, &vpScene);
            updateFrameCB(m_sceneWidth, m_sceneHeight, 0.0f, 0.0f, 0.36f);
            m_context->OMSetBlendState(m_bsPremul.Get(), nullptr, 0xFFFFFFFF);
            m_context->PSSetShader(m_psFlamesComp.Get(), nullptr, 0);
            ID3D11ShaderResourceView* flmCompSrvs[3] = { nullptr, nullptr, m_flameHalfSrv.Get() };
            m_context->PSSetShaderResources(0, 3, flmCompSrvs);
            m_context->DrawIndexed(m_flameBoxMesh.indexCount, 0, 0);
            m_context->PSSetShaderResources(0, 3, nullSrvs);
        }

        // PASS 1d: Smoke Wisps + Sparks & Glowing Ash Flakes (rebind scene depth for particle soft-clip)
        ID3D11ShaderResourceView* srvDepth = m_sceneDepthSrv.Get();
        m_context->PSSetShaderResources(0, 1, &srvDepth);
        UploadParticles();
        m_context->RSSetState(m_rsNoCull.Get());
        m_context->IASetInputLayout(m_ilParticles.Get());
        m_context->VSSetShader(m_vsParticles.Get(), nullptr, 0);
        UINT pStride = sizeof(ParticleInstanceGpu);

        if (m_activeSmokeCount > 0) {
            m_context->OMSetBlendState(m_bsAlpha.Get(), nullptr, 0xFFFFFFFF);
            ID3D11Buffer* vbSmk = m_smokeInstVb.Get();
            m_context->IASetVertexBuffers(0, 1, &vbSmk, &pStride, &offset);
            m_context->PSSetShader(m_psSmoke.Get(), nullptr, 0);
            m_context->DrawInstanced(6, m_activeSmokeCount, 0, 0);
        }
        if (m_activeSparkCount > 0) {
            m_context->OMSetBlendState(m_bsAdditive.Get(), nullptr, 0xFFFFFFFF);
            ID3D11Buffer* vbSpk = m_sparkInstVb.Get();
            m_context->IASetVertexBuffers(0, 1, &vbSpk, &pStride, &offset);
            m_context->PSSetShader(m_psSparks.Get(), nullptr, 0);
            m_context->DrawInstanced(6, m_activeSparkCount, 0, 0);
        }
        m_context->PSSetShaderResources(0, 3, nullSrvs);

        // PASS 2: Half-Res Separable Gaussian Bloom
        D3D11_VIEWPORT vpBloom{0, 0, static_cast<float>(m_bloomWidth), static_cast<float>(m_bloomHeight), 0.0f, 1.0f};
        m_context->RSSetViewports(1, &vpBloom);
        m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        m_context->IASetInputLayout(nullptr);
        m_context->VSSetShader(m_vsPost.Get(), nullptr, 0);

        updateFrameCB(m_sceneWidth, m_sceneHeight, 0.0f, 0.0f, 0.36f);
        ID3D11RenderTargetView* rtvA = m_bloomRtvA.Get();
        m_context->OMSetRenderTargets(1, &rtvA, nullptr);
        ID3D11ShaderResourceView* srvScene = m_sceneHdrSrv.Get();
        m_context->PSSetShaderResources(0, 1, &srvScene);
        m_context->PSSetShader(m_psBrightPass.Get(), nullptr, 0);
        m_context->Draw(3, 0);
        m_context->PSSetShaderResources(0, 3, nullSrvs);

        const float blurScales[2] = { 1.35f, 3.10f };
        m_context->PSSetShader(m_psBlur.Get(), nullptr, 0);
        for (float scale : blurScales) {
            ID3D11RenderTargetView* rtvB = m_bloomRtvB.Get();
            m_context->OMSetRenderTargets(1, &rtvB, nullptr);
            ID3D11ShaderResourceView* srvA = m_bloomSrvA.Get();
            m_context->PSSetShaderResources(0, 1, &srvA);
            updateFrameCB(m_bloomWidth, m_bloomHeight, scale / static_cast<float>(m_bloomWidth), 0.0f, 0.36f);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 3, nullSrvs);

            m_context->OMSetRenderTargets(1, &rtvA, nullptr);
            ID3D11ShaderResourceView* srvB = m_bloomSrvB.Get();
            m_context->PSSetShaderResources(0, 1, &srvB);
            updateFrameCB(m_bloomWidth, m_bloomHeight, 0.0f, scale / static_cast<float>(m_bloomHeight), 0.36f);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(0, 3, nullSrvs);
        }

        // PASS 3: Final ACES Filmic Composite + Heat Shimmer + IGN Dither
        float bloomIntensity = 0.34f + 0.14f * m_fireIntensity;
        updateFrameCB(outW, outH, 0.0f, 0.0f, bloomIntensity);
        D3D11_VIEWPORT vpOut{0, 0, static_cast<float>(outW), static_cast<float>(outH), 0.0f, 1.0f};
        m_context->OMSetRenderTargets(1, &targetRtv, nullptr);
        m_context->RSSetViewports(1, &vpOut);
        ID3D11ShaderResourceView* srvs[2] = { m_sceneHdrSrv.Get(), m_bloomSrvA.Get() };
        m_context->PSSetShaderResources(0, 2, srvs);
        m_context->PSSetShader(m_psComposite.Get(), nullptr, 0);
        m_context->Draw(3, 0);
        m_context->PSSetShaderResources(0, 3, nullSrvs);

        ++m_frameCount;
    }

    SceneDescriptor m_desc{};

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    uint32_t m_width = 1920, m_height = 1080;
    uint32_t m_sceneWidth = 1920, m_sceneHeight = 1080;
    uint32_t m_bloomWidth = 960, m_bloomHeight = 540;
    float m_renderScale = 1.0f;
    float m_taskbarBottomFrac = 0.0f;
    std::wstring m_shaderDir;
    std::wstring m_assetDir;
    bool m_soundForceOff = false;

    int m_skyMood = 0;
    float m_fireIntensity = 0.68f;
    float m_starMilkyWay = 0.78f;
    float m_lakeBreeze = 0.35f;
    float m_moonPosX = -0.52f;
    bool m_soundEnabled = false;
    float m_soundVolume = 0.55f;

    bool m_previewRipple = false;
    bool m_previewMeteor = false;

    ComPtr<ID3D11Texture2D> m_sceneHdrTex, m_sceneDepthTex, m_bloomTexA, m_bloomTexB;
    ComPtr<ID3D11RenderTargetView> m_sceneHdrRtv, m_bloomRtvA, m_bloomRtvB;
    ComPtr<ID3D11DepthStencilView> m_sceneDsv;
    ComPtr<ID3D11ShaderResourceView> m_sceneHdrSrv, m_sceneDepthSrv, m_bloomSrvA, m_bloomSrvB;

    // Static backdrop cache (3-MRT + Depth + 1024x256 Reflection LUT) & half-res flame volume
    ComPtr<ID3D11Texture2D> m_cacheTex0, m_cacheTex1, m_cacheTex2, m_staticDepthTex, m_reflEnvTex, m_flameHalfTex;
    ComPtr<ID3D11RenderTargetView> m_cacheRtv0, m_cacheRtv1, m_cacheRtv2, m_reflEnvRtv, m_flameHalfRtv;
    ComPtr<ID3D11DepthStencilView> m_staticDsv;
    ComPtr<ID3D11ShaderResourceView> m_cacheSrv0, m_cacheSrv1, m_cacheSrv2, m_staticDepthSrv, m_reflEnvSrv, m_flameHalfSrv;
    bool m_staticCacheValid = false;
    int m_cachedMood = -1;
    float m_cachedStars = -1.0f;
    float m_cachedMoonPosX = -99.0f;
    uint32_t m_cachedSceneW = 0, m_cachedSceneH = 0;
    float m_cachedTaskbar = -1.0f;

    ComPtr<ID3D11Texture2D> m_moonTex, m_shoreAlbedoRoughTex, m_shoreNormalAoTex;
    ComPtr<ID3D11ShaderResourceView> m_moonSrv, m_shoreAlbedoRoughSrv, m_shoreNormalAoSrv;
    ComPtr<ID3D11Texture3D> m_noise3DTex;
    ComPtr<ID3D11ShaderResourceView> m_noise3DSrv;

    ComPtr<ID3D11VertexShader> m_vsBackdrop, m_vsGeo, m_vsFlames, m_vsParticles, m_vsPost;
    ComPtr<ID3D11PixelShader>  m_psBackdrop, m_psBakeBackdrop, m_psBakeRefl, m_psGeo;
    ComPtr<ID3D11PixelShader>  m_psFlames, m_psFlamesComp, m_psSparks, m_psSmoke;
    ComPtr<ID3D11PixelShader>  m_psBrightPass, m_psBlur, m_psComposite;
    ComPtr<ID3D11InputLayout>  m_ilGeo, m_ilFlames, m_ilParticles;

    ComPtr<ID3D11Buffer> m_cbFrame, m_sparkInstVb, m_smokeInstVb;
    ComPtr<ID3D11RasterizerState> m_rsCullBack, m_rsCullFront, m_rsNoCull;
    ComPtr<ID3D11DepthStencilState> m_dssDepthAlwaysWrite, m_dssDepthDefault, m_dssNoDepth;
    ComPtr<ID3D11BlendState> m_bsAlpha, m_bsPremul, m_bsAdditive;
    ComPtr<ID3D11SamplerState> m_samplerLinear, m_samplerAnisoWrap, m_samplerLinearWrap;

    GpuMesh m_campfireGeoMesh;
    GpuMesh m_flameBoxMesh;
    float m_stonePosData[14 * 4]{};

    std::vector<ParticleState> m_sparks;
    std::vector<ParticleState> m_smoke;
    uint32_t m_activeSparkCount = 0;
    uint32_t m_activeSmokeCount = 0;

    RippleSlot m_ripples[8]{};
    int m_nextRippleIdx = 0;
    MeteorSlot m_meteors[3]{};
    int m_nextMeteorIdx = 0;

    float m_simTime = 0.0f;
    float m_fireFlicker = 1.0f;
    float m_fireJitter[3]{};
    float m_nextAmbientMeteorTime = 8.5f;
    uint32_t m_rngState = 0x9E3779B9u;
    uint64_t m_frameCount = 0;

    float m_fireScreenUV[2]{ 0.62f, 0.78f };
    float m_fireHitRadiusUV[2]{ 0.14f, 0.16f };
    mutable std::mutex m_moonMutex;
    MoonCircle m_moonCircle{};

    CampfireSynth m_synth;
    WasapiAudioEngine m_audio;
};

} // namespace

std::unique_ptr<IWallpaperScene> CreateLakesideCampfireScene() {
    return std::make_unique<LakesideCampfireScene>();
}

} // namespace suite

// common.hlsli
// Shared constant buffer, fullscreen-triangle vertex shader, glass-space
// aspect-ratio projection, mood palettes, and hash/noise helpers for
// Rainy Night Windowpane Dynamic Wallpaper.

#ifndef RAINY_WINDOW_COMMON_HLSLI
#define RAINY_WINDOW_COMMON_HLSLI

static const float PI = 3.14159265359;
static const float TWO_PI = 6.28318530718;

cbuffer FrameParams : register(b0) {
    float2 uResolution;      // Current render target resolution
    float2 uOutputRes;       // Final output resolution
    float  uTime;
    float  uAspect;          // uOutputRes.x / uOutputRes.y
    float  uHorizonY;        // Normalized skyline horizon from bottom (0..1)
    int    uMood;            // 0 = Tokyo Neon, 1 = Warm Amber, 2 = Midnight Blue

    float  uRainIntensity;   // 0.0 .. 1.0
    float  uGlassMist;       // 0.0 .. 1.0
    float  uCityGlow;        // 0.0 .. 1.0
    int    uDropCount;       // Number of active physical hero drops

    int    uTrailCount;      // Number of active physical trail beads
    float  uBlurRadius;      // Pass-specific blur scale
    float  uDebugBorder;
    float  uBokehSize;       // 0.0 = tight crisp lights .. 0.55 = default .. 1.0 = dreamy wide bokeh

    // 16 horizontal screen-strip index ranges into X-sorted tDrops / tTrails:
    // x = dropStart, y = dropEnd, z = trailStart, w = trailEnd
    uint4  uStripRanges[16];
};

struct HeroDrop {
    float2 pos;     // Glass-space coords: x in [-glassHalfX, +glassHalfX], y in [0, glassHeight]
    float  radius;  // Physical radius in glass units
    float  stretch; // Vertical elongation (>= 1.0)
    float2 vel;     // Velocity in glass units/sec
    float  mass;    // Relative droplet thickness/depth
    float  seed;    // Per-drop organic irregularity seed
};

struct TrailBead {
    float2 pos;     // Glass-space coords
    float  radius;  // Small micro-bead radius
    float  alpha;   // Fade-out life (0..1)
};

struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

// Clockwise fullscreen triangle in D3D11 NDC (no vertex buffer needed)
VSOut VSMain(uint vid : SV_VertexID) {
    VSOut o;
    float2 pos = float2((vid == 2) ? 3.0 : -1.0, (vid == 1) ? 3.0 : -1.0);
    o.pos = float4(pos, 0.0, 1.0);
    // uv: (0,0) bottom-left, (1,1) top-right
    o.uv = pos * 0.5 + 0.5;
    return o;
}

// Convert bottom-up uv to D3D11 top-down texture sampling coordinates
float2 UvToTex(float2 uv) {
    return float2(uv.x, 1.0 - uv.y);
}

// Effective vertical glass units: 1.0 on landscape (>= 16:10), scaling up to ~1.52
// on 9:16 portrait so raindrops & bokeh stay gracefully sized on every aspect ratio.
float GetGlassHeightUnits(float aspect) {
    return lerp(1.52, 1.0, smoothstep(0.50, 1.35, aspect));
}

float2 UvToGlass(float2 uv, float aspect) {
    float hUnits = GetGlassHeightUnits(aspect);
    return float2((uv.x - 0.5) * aspect * hUnits, uv.y * hUnits);
}

float2 GlassToUv(float2 g, float aspect) {
    float hUnits = GetGlassHeightUnits(aspect);
    return float2(g.x / max(aspect * hUnits, 1e-4) + 0.5, g.y / max(hUnits, 1e-4));
}

// High-quality deterministic hashes & 2D noise (zero grid periodicity)
float hash11(float p) {
    p = frac(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return frac(p);
}

float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float2 hash22(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float3 hash32(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yxz + 33.33);
    return frac((p3.xxy + p3.yzz) * p3.zyx);
}

float valueNoise2D(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash12(i + float2(0.0, 0.0));
    float b = hash12(i + float2(1.0, 0.0));
    float c = hash12(i + float2(0.0, 1.0));
    float d = hash12(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

static const float2x2 OCT_ROT = float2x2(0.80, -0.60, 0.60, 0.80);

float fbm4(float2 p) {
    float v = 0.0;
    float a = 0.5;
    [unroll]
    for (int i = 0; i < 4; ++i) {
        v += a * valueNoise2D(p);
        p = mul(OCT_ROT, p) * 2.03 + float2(11.7, 23.1);
        a *= 0.5;
    }
    return v;
}

// Smooth luminance multiplier for the City Glow slider [0..1] -> [0.32 .. 1.65]
float GetCityGlowGain(float slider01) {
    float s = saturate(slider01);
    return (s <= 0.5)
        ? lerp(0.32, 1.00, s * 2.0)
        : lerp(1.00, 1.65, (s - 0.5) * 2.0);
}

struct MoodPalette {
    float3 skyZenith;
    float3 skyMid;
    float3 skyHorizon;
    float3 hazeTint;
    float3 streetBase;
    float3 glassTint;
    float3 neonA;      // Primary signature light
    float3 neonB;      // Secondary accent light
    float3 neonC;      // Warm window / streetlamp light
    float3 neonD;      // Deep tertiary accent
    float3 headlight;
    float3 taillight;
};

MoodPalette GetMoodPalette(int mood) {
    MoodPalette p;
    if (mood == 1) {
        // Warm Amber — cozy rainy downtown evening, tungsten gold & copper
        p.skyZenith  = float3(0.006, 0.005, 0.011);
        p.skyMid     = float3(0.022, 0.015, 0.020);
        p.skyHorizon = float3(0.095, 0.048, 0.022);
        p.hazeTint   = float3(0.180, 0.088, 0.036);
        p.streetBase = float3(0.016, 0.010, 0.008);
        p.glassTint  = float3(0.95,  0.86,  0.78);
        p.neonA      = float3(1.45,  0.82,  0.24); // rich tungsten gold
        p.neonB      = float3(1.30,  0.48,  0.14); // warm sodium orange
        p.neonC      = float3(1.22,  0.92,  0.60); // soft cream apartment window
        p.neonD      = float3(0.32,  0.72,  0.78); // subtle cool rainy contrast
        p.headlight  = float3(1.38,  1.15,  0.78);
        p.taillight  = float3(1.40,  0.16,  0.09);
    } else if (mood == 2) {
        // Midnight Blue — serene rainy Nordic/harbor night, cool sapphire & silver
        p.skyZenith  = float3(0.002, 0.005, 0.016);
        p.skyMid     = float3(0.008, 0.020, 0.048);
        p.skyHorizon = float3(0.030, 0.068, 0.125);
        p.hazeTint   = float3(0.055, 0.115, 0.195);
        p.streetBase = float3(0.006, 0.012, 0.024);
        p.glassTint  = float3(0.76,  0.90,  1.05);
        p.neonA      = float3(0.32,  0.92,  1.45); // crisp ice cyan
        p.neonB      = float3(0.28,  0.56,  1.38); // cobalt sapphire
        p.neonC      = float3(1.18,  0.92,  0.54); // cozy warm distant apartment
        p.neonD      = float3(0.82,  0.96,  1.25); // moonlight silver-blue
        p.headlight  = float3(1.15,  1.25,  1.38);
        p.taillight  = float3(1.25,  0.22,  0.26);
    } else {
        // Tokyo Neon (default) — deep rainy indigo with electric cyan, rose-magenta & amber
        p.skyZenith  = float3(0.003, 0.006, 0.020);
        p.skyMid     = float3(0.012, 0.018, 0.046);
        p.skyHorizon = float3(0.048, 0.052, 0.118);
        p.hazeTint   = float3(0.088, 0.072, 0.165);
        p.streetBase = float3(0.009, 0.010, 0.022);
        p.glassTint  = float3(0.84,  0.92,  1.05);
        p.neonA      = float3(0.14,  1.02,  1.42); // electric cyan
        p.neonB      = float3(1.42,  0.22,  0.68); // Tokyo magenta-rose
        p.neonC      = float3(1.38,  0.80,  0.26); // warm lantern amber
        p.neonD      = float3(0.66,  0.34,  1.35); // neon indigo-violet
        p.headlight  = float3(1.30,  1.18,  0.92);
        p.taillight  = float3(1.45,  0.14,  0.24);
    }
    return p;
}

float3 PickNeonColor(MoodPalette pal, float h) {
    if (h < 0.32) return pal.neonA;
    if (h < 0.58) return pal.neonB;
    if (h < 0.84) return pal.neonC;
    return pal.neonD;
}

#endif

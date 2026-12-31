// common.hlsli
// Shared constant buffer, fullscreen-triangle vertex shader, aspect-adaptive
// camera/moon projection, noise/FBM helpers, night sky gradient, and cloud model
// used across all three rendering passes so sky and ocean reflections match.

#ifndef MOONLIT_COMMON_HLSLI
#define MOONLIT_COMMON_HLSLI

static const float PI = 3.14159265359;

cbuffer FrameParams : register(b0) {
    float2 uResolution;
    float  uTime;
    float  uAspect;
    float  uHorizonY;
    float  uDebugBorder;
    float  uStarAmount;     // 0.0 .. 1.0
    float  uCloudVolume;    // 0.0 .. 1.0
    float  uMoonPosX;       // -1.0 .. +1.0 (maps to central 60% horizontal range: 20%..80% screen width)
    float  uMoonBrightness; // 0.35 .. 1.75 (linear radiance multiplier, default 1.0)
    float2 uPad;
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

// Adaptive focal length: keeps 32:9 cinematic without fisheye, opens FOV gracefully on 9:20 vertical
float GetAdaptiveFocal(float aspect) {
    return lerp(0.92, 1.68, smoothstep(0.42, 1.50, aspect));
}

// 3D view ray where uv.y == horizonY maps cleanly to ray.y == 0
float3 GetViewRay(float2 uv, float aspect, float horizonY) {
    float focal = GetAdaptiveFocal(aspect);
    float2 ndc = float2((uv.x - 0.5) * aspect, uv.y - horizonY);
    return normalize(float3(ndc.x, ndc.y, focal));
}

// Moon 3D direction: maps uMoonPosX in [-1, 1] to exact [20%, 80%] screen width across all aspect ratios
float3 GetMoonDir(float aspect, float horizonY, float moonPosX) {
    float screenU = 0.5 + clamp(moonPosX, -1.0, 1.0) * 0.30;
    float screenV = lerp(0.69, 0.74, smoothstep(0.42, 1.50, aspect));
    return GetViewRay(float2(screenU, screenV), aspect, horizonY);
}

// Angular radius of the moon disc in radians, scaled softly across 32:9 to 9:20
// so the moon stays a natural visual fraction of the viewport on any monitor.
float GetMoonAngularRadius(float aspect) {
    float focal = GetAdaptiveFocal(aspect);
    return 0.044 * lerp(0.66, 1.0, smoothstep(0.42, 1.45, aspect)) * (1.68 / max(focal, 0.9)) * 0.88;
}

// High-quality hash & 2D value noise (zero visible grid periodicity)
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

// Rotation matrix applied between FBM octaves to break up axis-aligned grid artifacts.
static const float2x2 OCTAVE_ROT = float2x2(0.80, -0.60, 0.60, 0.80);

// 5-octave rotated fractional Brownian motion used for fine cloud structure.
float fbm5(float2 p) {
    float v = 0.0;
    float a = 0.5;
    [unroll]
    for (int i = 0; i < 5; ++i) {
        v += a * valueNoise2D(p);
        p = mul(OCTAVE_ROT, p) * 2.03 + float2(17.1, 31.7);
        a *= 0.5;
    }
    return v;
}

// 4-octave FBM used for domain warping and secondary cloud banks.
float fbm4(float2 p) {
    float v = 0.0;
    float a = 0.5;
    [unroll]
    for (int i = 0; i < 4; ++i) {
        v += a * valueNoise2D(p);
        p = mul(OCTAVE_ROT, p) * 2.02 + float2(11.3, 23.9);
        a *= 0.5;
    }
    return v;
}

// Deep, moody cinematic night sky (true linear HDR values — rich midnight indigo, controlled lunar glow)
float3 EvalBaseNightSky(float3 dir, float3 moonDir) {
    float y = saturate(dir.y);
    float moonCos = max(dot(dir, moonDir), 0.0);

    float3 zenithCol  = float3(0.0005, 0.0014, 0.0048);
    float3 midSkyCol  = float3(0.0022, 0.0056, 0.0150);
    float3 horizonCol = float3(0.0095, 0.0195, 0.0385);

    float3 sky = lerp(horizonCol, midSkyCol, smoothstep(0.0, 0.22, y));
    sky = lerp(sky, zenithCol, smoothstep(0.14, 0.65, y));

    // Subtle silvery-blue horizon mist concentrated beneath the moon's azimuth
    float horzMist = exp(-y * 11.5);
    float2 dirXZ = normalize(dir.xz + float2(1e-5, 1e-5));
    float2 moonXZ = normalize(moonDir.xz + float2(1e-5, 1e-5));
    float azGlow = pow(max(dot(dirXZ, moonXZ), 0.0), 3.5);
    float mb = max(uMoonBrightness, 0.25);
    sky += float3(0.012, 0.024, 0.044) * horzMist * (0.35 + 0.95 * azGlow * lerp(0.5, 1.0, saturate(mb)));

    // Controlled, silky atmospheric lunar Mie scattering scaled by moon brightness
    float wideGlow  = pow(moonCos, 10.0)  * 0.030 * mb;
    float midGlow   = pow(moonCos, 48.0)  * 0.075 * mb;
    float tightGlow = pow(moonCos, 240.0) * 0.185 * mb;
    sky += float3(0.24, 0.40, 0.68) * wideGlow;
    sky += float3(0.48, 0.66, 0.92) * midGlow;
    sky += float3(0.82, 0.90, 1.00) * tightGlow;

    return sky;
}

// Dramatic drifting nocturnal clouds with crisp lunar silver-linings, controlled by uCloudVolume (0..1)
void EvalMoonlitClouds(float3 dir, float3 moonDir, float time, float cloudVolume,
                       out float3 cloudCol, out float cloudAlpha) {
    cloudCol = float3(0.0, 0.0, 0.0);
    cloudAlpha = 0.0;

    if (dir.y <= 0.002 || cloudVolume <= 0.001) return;

    float moonCos = max(dot(dir, moonDir), 0.0);

    float domeT = 1.0 / (dir.y + 0.15);
    float2 cloudUV = dir.xz * domeT;

    // Layer 1: Wispy high-altitude nocturnal cloud streaks
    float2 p1 = cloudUV * 0.44 + float2(time * 0.0075, time * 0.0018);
    float warp1 = fbm4(p1 * 0.8 + float2(3.1, 7.4));
    float n1 = fbm5(p1 + float2(warp1 * 0.72, -warp1 * 0.48));

    // Layer 2: Slower drifting mid-sky cloud banks
    float2 p2 = cloudUV * 0.25 + float2(time * 0.0038, -time * 0.0012) + float2(14.7, 8.2);
    float n2 = fbm4(p2 + float2(warp1 * 0.35, warp1 * 0.25));

    // Coverage threshold responds smoothly to cloudVolume (0 = clear, 0.55 = balanced, 1.0 = dramatic full cover)
    float covLo1 = lerp(0.76, 0.28, cloudVolume);
    float covHi1 = covLo1 + lerp(0.18, 0.38, cloudVolume);
    float covLo2 = lerp(0.80, 0.34, cloudVolume);
    float covHi2 = covLo2 + lerp(0.18, 0.36, cloudVolume);

    float d1 = smoothstep(covLo1, covHi1, n1);
    float d2 = smoothstep(covLo2, covHi2, n2);
    float density = saturate(d1 * 0.65 + d2 * 0.55) * smoothstep(0.0, 0.12, cloudVolume);

    // Fade smoothly near horizon mist and allow translucent mist veil across the moon without erasing it
    float horzFade = smoothstep(0.006, 0.13, dir.y);
    float moonClearing = lerp(1.0, 0.38, pow(moonCos, 52.0));
    density *= horzFade * moonClearing;

    if (density <= 0.001) return;

    // Directional silver-lining lighting: measure cloud thinning toward the moon
    float2 moonStep = normalize(moonDir.xz - dir.xz + 1e-4) * 0.085;
    float towardMoon = fbm4(p1 + moonStep + float2(warp1 * 0.72, -warp1 * 0.48));
    float edgeThin = saturate(1.0 - smoothstep(covLo1 - 0.04, covHi1 - 0.02, towardMoon));

    float forwardScatter = pow(moonCos, 8.0) * 0.95 + pow(moonCos, 38.0) * 1.55;
    float silverLining = edgeThin * (0.18 + forwardScatter);

    // Deep dark-indigo cloud bellies contrasted against luminous silvery-blue rims
    float mb = max(uMoonBrightness, 0.25);
    float3 darkBelly   = float3(0.0022, 0.0046, 0.0115);
    float3 ambientRim  = float3(0.0180, 0.0320, 0.0600);
    float3 litSilver   = float3(0.28, 0.42, 0.64) * silverLining * lerp(0.55, 1.0, saturate(mb));
    float3 nearMoonRim = float3(0.78, 0.88, 1.00) * pow(moonCos, 22.0) * (0.25 + 0.75 * edgeThin) * 0.55 * mb;

    cloudCol = lerp(darkBelly, ambientRim, saturate(edgeThin * 0.7)) + litSilver + nearMoonRim;
    cloudCol = lerp(float3(0.0095, 0.0195, 0.0385), cloudCol, smoothstep(0.01, 0.20, dir.y));
    cloudAlpha = saturate(density * lerp(0.55, 0.84, cloudVolume));
}

#endif

// common.hlsli
// Shared constant buffers, noise math, shoreline geometry, firelight helpers,
// and camera ray helpers shared across backdrop, campfire, volumetric flames,
// particles, and post-processing passes.

#ifndef LAKESIDE_CAMPFIRE_COMMON_HLSLI
#define LAKESIDE_CAMPFIRE_COMMON_HLSLI

static const float PI     = 3.14159265359;
static const float TWO_PI = 6.28318530718;

cbuffer FrameCB : register(b0) {
    float4x4 gViewProj;
    float4x4 gInvViewProj;
    float4   gEyePosTime;       // xyz = eye pos, w = elapsed time (sec)
    float4   gCamRight;         // xyz = cam right, w = aspect ratio
    float4   gCamUp;            // xyz = cam up,    w = tan(fovY * 0.5)
    float4   gCamForward;       // xyz = cam fwd,   w = taskbarBottomFrac
    float4   gResolution;       // xy = out/scene res, zw = 1/res
    float4   gSettings;         // x = fireIntensity (0..1), y = starMilkyWay (0..1), z = lakeBreeze (0..1), w = skyMood (0=MW, 1=Moon, 2=Aurora)
    float4   gFireState;        // xyz = fire world pos (0, 0.225, 0), w = flicker multiplier (incl. stoke!)
    float4   gFireExtra;        // x = stokeFlare (0..1), y = windDirX, z = fireScreenU, w = fireScreenV
    float4   gFireJitter;       // xyz = live flame light center offset, w = heatShimmerStrength
    float4   gMoonDir;          // xyz = 3D unit vector toward draggable Moon, w = moonActive (1 in Moonlit mood)
    float4   gMoonScreen;       // x = screenU, y = screenV, z = discRadUV, w = moonGlowScale
    float4   gRipples[8];       // xy = world XZ on lake (y=0), z = startTime, w = strength
    float4   gMeteors[3];       // xy = dirStart azimuth/elev, z = startTime, w = angle/seed
    float4   gStonePos[14];     // xyz = stone world center, w = radius (for radial shore shadows & contact AO)
    float4   gPostParams;       // xy = blurDirTexel, z = bloomIntensity, w = frameIndex
};

// -------------------------------------------------------------------------
// Fast deterministic hashes & procedural noise (2D & 3D)
// -------------------------------------------------------------------------
float Hash11(float p) {
    p = frac(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return frac(p);
}

float Hash21(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float2 Hash22(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float Hash31(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float3 Hash33(float3 p) {
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.xxy + p.yxx) * p.zyx);
}

float Noise2D(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = Hash21(i);
    float b = Hash21(i + float2(1.0, 0.0));
    float c = Hash21(i + float2(0.0, 1.0));
    float d = Hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float Noise3D(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * (3.0 - 2.0 * f);

    float n000 = Hash31(i + float3(0, 0, 0));
    float n100 = Hash31(i + float3(1, 0, 0));
    float n010 = Hash31(i + float3(0, 1, 0));
    float n110 = Hash31(i + float3(1, 1, 0));
    float n001 = Hash31(i + float3(0, 0, 1));
    float n101 = Hash31(i + float3(1, 0, 1));
    float n011 = Hash31(i + float3(0, 1, 1));
    float n111 = Hash31(i + float3(1, 1, 1));

    float nx00 = lerp(n000, n100, u.x);
    float nx10 = lerp(n010, n110, u.x);
    float nx01 = lerp(n001, n101, u.x);
    float nx11 = lerp(n011, n111, u.x);
    float nxy0 = lerp(nx00, nx10, u.y);
    float nxy1 = lerp(nx01, nx11, u.y);
    return lerp(nxy0, nxy1, u.z);
}

float Fbm2D(float2 p, int octaves) {
    float val = 0.0;
    float amp = 0.5;
    float2x2 rot = float2x2(0.80, -0.60, 0.60, 0.80);
    [unroll]
    for (int i = 0; i < 5; ++i) {
        if (i >= octaves) break;
        val += amp * Noise2D(p);
        p = mul(rot, p) * 2.04 + float2(17.1, 31.7);
        amp *= 0.5;
    }
    return val;
}

float Fbm3D(float3 p, int octaves) {
    float val = 0.0;
    float amp = 0.5;
    [unroll]
    for (int i = 0; i < 4; ++i) {
        if (i >= octaves) break;
        val += amp * Noise3D(p);
        p = p * 2.05 + float3(13.7, 29.3, 47.1);
        amp *= 0.5;
    }
    return val;
}

float InterleavedGradientNoise(float2 pixelPos) {
    float3 magic = float3(0.06711056, 0.00583715, 52.9829189);
    return frac(magic.z * frac(dot(pixelPos, magic.xy)));
}

// -------------------------------------------------------------------------
// Shoreline curve & elevation (must match CPU mesh placement!)
// -------------------------------------------------------------------------
float ShoreEdgeZ(float x) {
    float dx = x - 0.30;
    float peninsula = -1.85 * exp(-0.105 * dx * dx);
    float leftBay   = 1.75 * smoothstep(-0.75, -5.8, x);
    float rightCove = 0.55 * smoothstep(2.4, 8.2, x);
    float wiggle    = 0.22 * sin(x * 0.72 + 0.4) + 0.11 * sin(x * 1.85 - 0.9) + 0.045 * cos(x * 3.7);
    return peninsula + leftBay + rightCove + wiggle;
}

float ShoreHeight(float2 xz) {
    float edgeZ = ShoreEdgeZ(xz.x);
    float dShore = xz.y - edgeZ;
    if (dShore <= 0.0) return -0.05;

    // Gentle lakeside gravel slope rising to ~0.235m near campfire
    float baseH = 0.235 * (1.0 - exp(-dShore * 0.95));

    // Organic small cobbles and pebbles outside the flat firepit center
    float rFire = length(xz - gFireState.xz);
    float pitFlatten = smoothstep(0.95, 1.85, rFire);

    float cobble = (Noise2D(xz * 2.8) - 0.45) * 0.055 * smoothstep(0.15, 0.85, dShore) * pitFlatten;
    float bankRise = 0.18 * smoothstep(1.2, 5.5, dShore) * (0.4 + 0.6 * Noise2D(xz * 0.45));
    return baseH + cobble + bankRise;
}

// -------------------------------------------------------------------------
// Firelight color & blackbody palette
// -------------------------------------------------------------------------
float3 FirelightColor() {
    float stoke = gFireExtra.x;
    float3 warmAmber = float3(1.00, 0.46, 0.13);
    float3 hotGold   = float3(1.00, 0.65, 0.26);
    return lerp(warmAmber, hotGold, saturate(stoke * 0.65));
}

float3 BlackbodyFireColor(float temp01) {
    // Rich photorealistic wood-fire temperature ramp:
    // 0.0 = deep ember crimson, 0.34 = saturated fiery orange, 0.68 = warm gold, 1.0 = incandescent yellow-white
    float t = saturate(temp01);
    float3 c0 = float3(0.42, 0.032, 0.004);
    float3 c1 = float3(1.00, 0.22,  0.015);
    float3 c2 = float3(1.00, 0.58,  0.10);
    float3 c3 = float3(1.00, 0.92,  0.70);
    if (t < 0.34) return lerp(c0, c1, t / 0.34);
    if (t < 0.70) return lerp(c1, c2, (t - 0.34) / 0.36);
    return lerp(c2, c3, (t - 0.70) / 0.30);
}

// Radial shadow + sharp contact ambient occlusion cast by the 14 campfire ring boulders
float2 ComputeStoneRingShadowAndAO(float3 worldPos) {
    float3 lightPos = gFireState.xyz + float3(0.0, 0.48, 0.0) + gFireJitter.xyz * 0.35;
    float2 toP = worldPos.xz - lightPos.xz;
    float distP = length(toP);
    float2 dirP = toP / max(distP, 1e-4);

    float shadow = 1.0;
    float contactAO = 1.0;

    [loop]
    for (int i = 0; i < 14; ++i) {
        float3 sp = gStonePos[i].xyz;
        float sr  = gStonePos[i].w;

        // Crisp dark ground contact shadow right around each boulder footprint
        float dStone = length(worldPos.xz - sp.xz);
        float aoRing = smoothstep(sr * 0.72, sr * 1.48, dStone);
        contactAO *= lerp(0.28, 1.0, aoRing);

        if (distP >= 1.02) {
            float2 toS = sp.xz - lightPos.xz;
            float proj = dot(toS, dirP);
            if (proj > 0.35 && proj < distP + sr * 0.45) {
                float2 perpVec = toS - dirP * proj;
                float perp = length(perpVec);
                float past = max(0.0, distP - proj);
                // Crisp near-stone umbra widening softly with distance
                float penumbra = sr * (0.94 + 0.14 * past);
                float occ = 1.0 - smoothstep(sr * 0.42, penumbra, perp);
                float heightAtten = smoothstep(0.08, 0.38, sp.y + sr * 0.58 - worldPos.y);
                shadow *= (1.0 - occ * 0.78 * heightAtten);
            }
        }
    }
    return float2(saturate(shadow), saturate(contactAO));
}

// -------------------------------------------------------------------------
// Fullscreen triangle vertex shader helper
// -------------------------------------------------------------------------
struct FullscreenVSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

FullscreenVSOut FullscreenTriangleVS(uint vid : SV_VertexID) {
    FullscreenVSOut o;
    float2 p = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? -3.0 : 1.0);
    o.pos = float4(p, 0.0, 1.0);
    o.uv  = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return o;
}

float3 ReconstructWorldRay(float2 uv) {
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 nearP = mul(gInvViewProj, float4(ndc, 0.0, 1.0));
    float4 farP  = mul(gInvViewProj, float4(ndc, 1.0, 1.0));
    float3 p0 = nearP.xyz / nearP.w;
    float3 p1 = farP.xyz / farP.w;
    return normalize(p1 - p0);
}

#endif

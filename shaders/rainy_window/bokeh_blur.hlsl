// bokeh_blur.hlsl (Pass 2 — Smooth Optical Bokeh Gather + Layered Bokeh Orbs)
// Produces a velvety, photographic out-of-focus night cityscape with rich dark
// midnight negative space, smooth noise-rotated 32-tap Vogel-disk bokeh gather,
// and 3 depth planes of crisp-edged circular optical bokeh discs with subtle
// spherical-aberration rims and gentle traffic drift.

#include "common.hlsli"

Texture2D<float4> tCitySharp : register(t0);
SamplerState      sLinear    : register(s0);

// Evaluates a depth plane of circular optical bokeh discs in glass-space
float3 EvalBokehPlane(float2 gPos, float2 cellSize, float radMin, float radMax,
                      float yMin, float yMax, float driftSpeed, float seed,
                      float densityThresh, float intensity, float bokehAmt, MoodPalette pal) {
    float2 moved = gPos + float2(uTime * driftSpeed, 0.0);
    float2 baseCell = floor(moved / cellSize);
    float3 accum = float3(0.0, 0.0, 0.0);

    // Smooth optical focus-ring scaling: 0% -> 0.34x crisp pinpoint city lights,
    // 55% (default) -> 1.00x balanced bokeh, 100% -> 1.56x dreamy wide bokeh discs
    float sizeScale = (bokehAmt <= 0.55)
        ? lerp(0.34, 1.00, bokehAmt / 0.55)
        : lerp(1.00, 1.56, (bokehAmt - 0.55) / 0.45);
    // Keep tighter pinpoints crisp and large wide discs silky-feathered
    float edgeIn  = lerp(0.42, 0.62, bokehAmt);
    float edgeOut = lerp(1.04, 1.18, bokehAmt);
    float ringAmt = lerp(0.14, 0.38, bokehAmt);
    // Gentle energy conservation so huge discs stay lush without blowing out and small lights stay jewelled
    float energyComp = lerp(1.18, 0.84, bokehAmt);

    [unroll]
    for (int oy = -1; oy <= 1; ++oy) {
        [unroll]
        for (int ox = -1; ox <= 1; ++ox) {
            float2 cell = baseCell + float2((float)ox, (float)oy);
            float3 rnd = hash32(cell + float2(seed, seed * 1.73));
            float rnd2 = hash12(cell * 1.91 + float2(seed * 2.3, 17.1));

            if (rnd.z > densityThresh) continue;

            float2 center = (cell + float2(0.16, 0.16) + rnd.xy * 0.68) * cellSize;
            float screenY = center.y / max(GetGlassHeightUnits(uAspect), 0.1);
            if (screenY < yMin || screenY > yMax) continue;

            float bandFade = smoothstep(yMin, yMin + 0.08, screenY) *
                             (1.0 - smoothstep(yMax - 0.12, yMax, screenY));

            float r = lerp(radMin, radMax, pow(rnd2, 1.45)) * sizeScale;
            float2 d = (moved - center) / max(r, 1e-4);
            float dist = length(d);
            if (dist > 1.25) continue;

            // Authentic optical aperture bokeh disc:
            // velvety luminous interior + subtle bright spherical-aberration ring + silky feathered edge
            float softDisc  = 1.0 - smoothstep(edgeIn, edgeOut, dist);
            float outerRing = smoothstep(0.58, 0.86, dist) * (1.0 - smoothstep(0.86, edgeOut, dist));
            float profile   = softDisc * 0.66 + outerRing * ringAmt;

            float pulse = 0.86 + 0.14 * sin(uTime * (0.40 + rnd.x * 0.75) + rnd.y * TWO_PI);

            float3 orbCol;
            if (screenY < uHorizonY - 0.05 && rnd2 > 0.60) {
                orbCol = (rnd.x > 0.46) ? pal.taillight : pal.headlight;
            } else {
                orbCol = PickNeonColor(pal, frac(rnd.x * 1.37 + rnd2 * 0.71));
            }

            float bScale = (0.38 + 0.72 * rnd.y) * intensity * energyComp * bandFade * pulse;
            accum += orbCol * profile * bScale;
        }
    }
    return accum;
}

float4 PSMain(VSOut inp) : SV_TARGET {
    float2 uv = inp.uv;
    float2 texUV = UvToTex(uv);
    MoodPalette pal = GetMoodPalette(uMood);
    float glowGain = GetCityGlowGain(uCityGlow);
    float bokehAmt = saturate(uBokehSize);

    // 1. 48-tap Vogel-disk optical bokeh gather (silky smooth across 0%..100% Bokeh Size, zero grain!)
    float hUnits = GetGlassHeightUnits(uAspect);
    float blurBase = (bokehAmt <= 0.55)
        ? lerp(0.0036, 0.0185, bokehAmt / 0.55)
        : lerp(0.0185, 0.0285, (bokehAmt - 0.55) / 0.45);
    float blurH = blurBase / hUnits;
    float cornerBoost = 1.0 + 0.20 * dot((uv - 0.5) * 1.35, (uv - 0.5) * 1.35);
    float2 radiusUV = float2(blurH / max(uAspect, 0.2), blurH) * cornerBoost;

    static const float GOLDEN_ANGLE = 2.39996323;
    static const int TAPS = 48;
    // Gentle deterministic rotation (0.35 rad jitter breaks ring patterns without high-freq stipple!)
    float angleJitter = frac(52.9829189 * frac(dot(inp.pos.xy, float2(0.06711056, 0.00583715)))) * 0.45;

    float3 sumCol = float3(0.0, 0.0, 0.0);
    float  sumW   = 0.0;
    float  lumaBoost = lerp(0.70, 2.35, bokehAmt);

    [unroll]
    for (int i = 0; i < TAPS; ++i) {
        float fi = (float)i + 0.5;
        float r = sqrt(fi / (float)TAPS);
        float a = fi * GOLDEN_ANGLE + angleJitter;
        float2 off = float2(cos(a), sin(a)) * r * radiusUV;

        float3 s = tCitySharp.SampleLevel(sLinear, clamp(texUV + off, 0.002, 0.998), 0).rgb;
        float luma = dot(s, float3(0.2126, 0.7152, 0.0722));
        float w = 1.0 + luma * lumaBoost;
        sumCol += s * w;
        sumW += w;
    }

    float3 bokehBg = sumCol / max(sumW, 1e-4);

    // 2. Three layered depth planes of silky analytical circular optical bokeh orbs
    // Balanced density with lush dark negative space so each glowing disc sings!
    float2 gPos = UvToGlass(uv, uAspect);
    float horz = uHorizonY;

    // Far plane: crisp small-medium city window & neon bokeh clustered along skyline
    float3 bFar = EvalBokehPlane(
        gPos, float2(0.084, 0.074), 0.011, 0.024,
        max(horz - 0.14, 0.03), min(horz + 0.25, 0.65),
        0.000, 11.3, 0.36, 0.36, bokehAmt, pal);

    // Mid plane: signature glowing neon & warm streetlight bokeh orbs
    float3 bMid = EvalBokehPlane(
        gPos, float2(0.165, 0.135), 0.022, 0.044,
        0.03, min(horz + 0.20, 0.60),
        0.0030, 37.9, 0.36, 0.36, bokehAmt, pal);

    // Near plane: soft dreamy foreground streetlamp/traffic bokeh orbs (fades gently at tight focus)
    float nearAmt = lerp(0.11, 0.25, bokehAmt);
    float3 bNear = EvalBokehPlane(
        gPos, float2(0.300, 0.230), 0.038, 0.068,
        0.02, min(horz + 0.08, 0.48),
        -0.0055, 83.1, 0.30, nearAmt, bokehAmt, pal);

    // Soft highlight knee keeps overlapping bokeh rich & saturated rather than clipping to white
    float knee = lerp(0.30, 0.46, bokehAmt);
    float3 orbs = (bFar + bMid + bNear) * glowGain;
    orbs = orbs / (1.0 + orbs * knee);

    float3 result = bokehBg + orbs;
    return float4(result, 1.0);
}

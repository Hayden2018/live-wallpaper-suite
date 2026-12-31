// window_glass.hlsl (Pass 4 — Photographic Rainy Windowpane Optics)
// Combines:
//   - Smooth frosted condensation (tCityMist + soft misty glass veil) vs.
//     crystal-clear wiped tracks & raindrop paths (tCityBokeh) with zero edge outlines
//   - Subtle translucent micro-condensation beads on frosted areas (cleared cleanly where wiped)
//   - Procedural ambient raindrops + delicate bead trails (aspect-normalized glass space)
//   - Physical hero sliding & coalescing raindrops + trail beads (StructuredBuffers)
//     with smooth liquid metaball merging, inverted plano-convex lens refraction
//     sampling crisp tCitySharp, subtle chromatic dispersion, contact meniscus shadow,
//     crisp sky specular glints, and warm/neon lower internal caustics
//   - Whisper-soft distant falling rain streaks catching city glow outside

#include "common.hlsli"

Texture2D<float4>          tCitySharp : register(t0);
Texture2D<float4>          tCityBokeh : register(t1);
Texture2D<float4>          tCityMist  : register(t2);
StructuredBuffer<HeroDrop> tDrops     : register(t3);
StructuredBuffer<TrailBead>tTrails    : register(t4);
SamplerState               sLinear    : register(s0);

// Smooth polynomial min for organic liquid meniscus merging between colliding drops
float smin(float a, float b, float k) {
    float h = saturate(0.5 + 0.5 * (b - a) / max(k, 1e-5));
    return lerp(b, a, h) - k * h * (1.0 - h);
}

// Evaluates a physical gravity-pulled teardrop dome
float EvalTeardropShape(float2 local, float radius, float stretch, float seed, out float2 domeNormal) {
    float wobble = sin(local.y / max(radius, 1e-4) * 2.3 + seed * 6.283) * 0.055 * (stretch - 1.0);
    float2 q = float2(local.x - wobble * radius, local.y);

    float ny = q.y / max(radius * stretch, 1e-4);
    float widthMod = 1.0 - 0.28 * saturate(ny) + 0.11 * saturate(-ny);
    float2 p = float2(q.x / max(radius * widthMod, 1e-4), ny);

    float r = length(p);
    domeNormal = p;
    return r;
}

// Translucent condensation micro-beads on misty/rainy glass (subtle, never harsh white dots)
void EvalMicroBeadLayer(float2 gPos, float densityScale, float mistAmt,
                        inout float dropMask, inout float2 dropNormal, inout float dropThickness, inout float microWeight) {
    float2 scaled = gPos * densityScale;
    float row = floor(scaled.y);
    scaled.x += 0.5 * frac(row * 0.5) * 2.0;

    float2 cell = floor(scaled);
    float2 f = frac(scaled) - 0.5;

    float3 rnd = hash32(cell + float2(19.3, 47.1));
    float thresh = lerp(0.14, 0.58, saturate(uRainIntensity * 0.65 + mistAmt * 0.55));
    if (rnd.z > thresh) return;

    float2 center = (rnd.xy - 0.5) * 0.56;
    float rad = lerp(0.08, 0.21, pow(hash12(cell * 2.7), 1.5));
    float2 d = (f - center) / max(rad, 1e-4);
    d.y *= 0.88;
    float r = length(d);
    if (r >= 1.06) return;

    float m = (1.0 - smoothstep(0.68, 1.04, r)) * 0.78;
    float h = sqrt(max(0.0, 1.0 - min(r * r, 1.0)));
    if (m > dropMask) {
        dropMask = max(dropMask, m);
        dropNormal = lerp(dropNormal, d * (0.55 + 0.35 * h), m);
        dropThickness = max(dropThickness, h * 0.24 * m);
        microWeight = max(microWeight, m);
    }
}

// Procedural medium ambient raindrops + narrow bead tracks
void EvalAmbientDropLayer(float2 gPos, float2 gridFreq, float layerSeed, float rainAmt,
                          inout float dropMask, inout float2 dropNormal, inout float dropThickness,
                          inout float heroBoost, inout float procClear) {
    if (rainAmt <= 0.01) return;

    float2 p = gPos * gridFreq;
    float colId = floor(p.x);
    float colRand = hash11(colId * 31.7 + layerSeed);

    float t = uTime * (0.16 + 0.12 * colRand) + colRand * 17.0;
    float cycle = floor(t);
    float ft = frac(t);
    float slip = smoothstep(0.20, 0.92, ft) + 0.10 * sin(ft * TWO_PI);
    p.y += slip + cycle;

    float2 cell = floor(p);
    float2 f = frac(p) - 0.5;
    float3 rnd = hash32(cell + float2(layerSeed, layerSeed * 2.1));

    if (rnd.z > rainAmt * 0.58) return;

    float wobbleX = sin(gPos.y * 15.0 + rnd.x * TWO_PI) * 0.10 + (rnd.x - 0.5) * 0.44;
    float dropY = (rnd.y - 0.5) * 0.46;
    float2 local = float2((f.x - wobbleX) / gridFreq.x, (f.y - dropY) / gridFreq.y);

    float rad = lerp(0.0052, 0.0112, pow(hash12(cell * 3.1 + layerSeed), 1.3));
    float stretch = lerp(1.10, 1.44, smoothstep(0.25, 0.85, ft));

    float2 n2;
    float r = EvalTeardropShape(local, rad, stretch, rnd.x, n2);

    // Subtle cleared track & tiny residual beads above sliding drop
    if (local.y > 0.0 && local.y < 0.095 && abs(local.x) < rad * 0.95) {
        float trailFade = 1.0 - smoothstep(0.0, 0.095, local.y);
        procClear = max(procClear, (1.0 - smoothstep(0.0, rad * 0.80, abs(local.x))) * trailFade * 0.65);

        float beadRow = floor(gPos.y * 135.0);
        float beadF = frac(gPos.y * 135.0) - 0.5;
        float bh = hash12(float2(colId + layerSeed, beadRow));
        if (bh > 0.58) {
            float bRad = rad * lerp(0.18, 0.34, bh) * trailFade;
            float2 bd = float2(local.x, beadF / 135.0) / max(bRad, 1e-4);
            float br = length(bd);
            if (br < 1.04) {
                float bm = (1.0 - smoothstep(0.70, 1.04, br)) * trailFade;
                if (bm > dropMask) {
                    dropMask = max(dropMask, bm);
                    dropNormal = lerp(dropNormal, bd * 0.72, bm);
                    dropThickness = max(dropThickness, sqrt(max(0.0, 1.0 - br * br)) * 0.38 * bm);
                    heroBoost = max(heroBoost, bm * 0.35);
                }
            }
        }
    }

    if (r < 1.08) {
        float m = 1.0 - smoothstep(0.92, 1.06, r);
        float h = sqrt(max(0.0, 1.0 - min(r * r, 1.0)));
        if (m > 0.001) {
            dropMask = max(dropMask, m);
            dropNormal = lerp(dropNormal, n2, m);
            dropThickness = max(dropThickness, h * 0.74 * m);
            heroBoost = max(heroBoost, m * 0.68);
        }
    }
}

// Whisper-soft distant rain streaks catching neon glow outside (never noisy over dark upper sky)
float EvalOutsideRainStreaks(float2 gPos, float rainAmt, float cityLum) {
    if (rainAmt <= 0.04) return 0.0;
    float2 p = float2(gPos.x + gPos.y * 0.11, gPos.y);
    float streaks = 0.0;

    [unroll]
    for (int i = 0; i < 2; ++i) {
        float fi = (float)i;
        float freqX = lerp(34.0, 56.0, fi);
        float freqY = lerp(1.8, 2.9, fi);
        float speed = lerp(2.2, 3.4, fi);

        float2 q = float2(p.x * freqX, p.y * freqY + uTime * speed + fi * 9.3);
        float2 cell = floor(q);
        float2 f = frac(q);
        float h = hash12(cell + float2(fi * 31.1, 7.7));
        if (h > 0.86 - 0.24 * rainAmt) {
            float sx = abs(f.x - (0.25 + 0.5 * hash12(cell * 2.3)));
            float lineMask = 1.0 - smoothstep(0.0, 0.14, sx);
            float lenMask = smoothstep(0.08, 0.40, f.y) * (1.0 - smoothstep(0.60, 0.94, f.y));
            streaks += lineMask * lenMask * lerp(0.45, 0.28, fi);
        }
    }
    // Only faintly illuminated where city light catches the rain outside
    return saturate(streaks) * rainAmt * saturate(0.18 + cityLum * 1.45);
}

float4 PSMain(VSOut inp) : SV_TARGET {
    float2 uv = inp.uv;
    float2 texUV = UvToTex(uv);
    float2 gPos = UvToGlass(uv, uAspect);
    MoodPalette pal = GetMoodPalette(uMood);
    float glowGain = GetCityGlowGain(uCityGlow);

    // 1. Organic frosted glass condensation (cooler edges fog slightly deeper than warm center)
    float2 edgeDist = (uv - 0.5) * 2.0;
    float edgeCool = smoothstep(0.12, 1.30, length(edgeDist * float2(0.84, 0.95)));
    float mistNoise = fbm4(gPos * 4.5 + float2(2.3, 4.7));
    float fineFrost = fbm4(gPos * 22.0 + float2(11.1, 6.4));
    float baseMist = saturate(uGlassMist * (0.76 + 0.34 * edgeCool) * (0.80 + 0.38 * mistNoise));

    // Evaluate raindrop surface fields
    float  dropMask      = 0.0;
    float2 dropNormal    = float2(0.0, 0.0);
    float  dropThickness = 0.0;
    float  heroBoost     = 0.0;
    float  microWeight   = 0.0;
    float  procClear     = 0.0;

    // 2. Delicate translucent micro-condensation beads on frosted glass
    EvalMicroBeadLayer(gPos, 62.0, baseMist, dropMask, dropNormal, dropThickness, microWeight);
    EvalMicroBeadLayer(gPos + float2(0.37, 0.19), 104.0, baseMist, dropMask, dropNormal, dropThickness, microWeight);

    // 3. Procedural medium ambient raindrops (2 offset layers)
    float rainAmt = saturate(uRainIntensity);
    EvalAmbientDropLayer(gPos, float2(9.2, 4.0), 13.7, rainAmt, dropMask, dropNormal, dropThickness, heroBoost, procClear);
    EvalAmbientDropLayer(gPos + float2(0.13, 0.27), float2(14.5, 6.2), 59.1, rainAmt * 0.80, dropMask, dropNormal, dropThickness, heroBoost, procClear);

    // 4. Physical trail beads left behind CPU-simulated hero sliding drops (16-strip binned!)
    int stripIdx = clamp((int)floor(uv.x * 16.0), 0, 15);
    uint4 stripRange = uStripRanges[stripIdx];

    [loop]
    for (uint ti = stripRange.z; ti < stripRange.w; ++ti) {
        TrailBead tb = tTrails[ti];
        float2 d = gPos - tb.pos;
        float rBound = tb.radius * 1.25;
        if (abs(d.x) > rBound || abs(d.y) > rBound) continue;

        float2 q = d / max(tb.radius, 1e-4);
        q.y *= 0.90;
        float r = length(q);
        if (r < 1.06) {
            float m = (1.0 - smoothstep(0.70, 1.04, r)) * tb.alpha;
            float h = sqrt(max(0.0, 1.0 - min(r * r, 1.0))) * 0.56;
            if (m > 0.01) {
                dropMask = max(dropMask, m * 0.88);
                dropNormal = lerp(dropNormal, q * 0.82, m);
                dropThickness = max(dropThickness, h * 0.85 * m);
                heroBoost = max(heroBoost, m * 0.36);
                microWeight *= (1.0 - m * 0.85);
            }
        }
    }

    // 5. Physical Hero Sliding & Merging Raindrops (16-strip binned + metaball coalescence!)
    float heroSdf = 10.0;
    float2 heroGrad = float2(0.0, 0.0);
    float heroMassAcc = 0.0;
    float heroWeightSum = 0.0;

    [loop]
    for (uint di = stripRange.x; di < stripRange.y; ++di) {
        HeroDrop hd = tDrops[di];
        float2 local = gPos - hd.pos;
        float maxRx = hd.radius * 1.55;
        float maxRy = hd.radius * hd.stretch * 1.55;
        if (abs(local.x) > maxRx || abs(local.y) > maxRy) continue;

        float2 n2;
        float rNorm = EvalTeardropShape(local, hd.radius, hd.stretch, hd.seed, n2);
        float sd = (rNorm - 1.0) * hd.radius;
        heroSdf = smin(heroSdf, sd, hd.radius * 0.38);

        float w = exp(-max(rNorm, 0.0) * max(rNorm, 0.0) * 1.75);
        heroGrad += n2 * w;
        heroMassAcc += hd.mass * w;
        heroWeightSum += w;
    }

    if (heroSdf < 0.004) {
        float pxSize = GetGlassHeightUnits(uAspect) / max(uOutputRes.y, 1.0);
        float aa = max(pxSize * 1.25, 0.0007);
        float hm = 1.0 - smoothstep(-aa, aa, heroSdf);
        if (hm > 0.001) {
            float2 hNorm = (heroWeightSum > 1e-4) ? (heroGrad / heroWeightSum) : float2(0.0, 0.0);
            float nLen = length(hNorm);
            if (nLen > 1.0) hNorm /= nLen;
            float avgMass = (heroWeightSum > 1e-4) ? (heroMassAcc / heroWeightSum) : 1.0;
            float domeH = sqrt(max(0.0, 1.0 - min(nLen * nLen, 1.0)));

            dropMask = max(dropMask, hm);
            dropNormal = lerp(dropNormal, hNorm, hm);
            dropThickness = max(dropThickness, domeH * saturate(0.78 + 0.32 * avgMass) * hm);
            heroBoost = max(heroBoost, hm);
            microWeight *= (1.0 - hm);
        }
    }

    // 6. Soft frosted condensation mist vs. clear glass bokeh
    float mistAmt = baseMist * (1.0 - procClear * 0.45);
    float3 cityBokeh = tCityBokeh.Sample(sLinear, texUV).rgb;
    float3 cityMist  = tCityMist.Sample(sLinear, texUV).rgb;

    float3 bgCol = lerp(cityBokeh, cityMist, saturate(mistAmt * 1.12));

    // Light-coupled frosted condensation veil: dark upper sky stays serene while bright
    // city bokeh scatters softly through misty glass
    float frostGrain = 0.86 + 0.28 * fineFrost;
    float mistLum = dot(cityMist, float3(0.2126, 0.7152, 0.0722));
    float steamBoost = mistAmt * (0.65 + 0.65 * mistAmt);
    float3 mistScatter = (cityMist * 0.30 + pal.skyHorizon * (0.020 + 0.24 * mistLum) + pal.glassTint * (0.0022 + 0.026 * mistLum)) * steamBoost * frostGrain;
    bgCol = bgCol * lerp(1.06, 0.76, mistAmt * 0.76) + mistScatter;

    // Delicate micro-frosted crystal texture strictly where city light illuminates mist
    float frostMicro = saturate(fineFrost - 0.40) * steamBoost * (0.008 + 0.12 * mistLum);
    bgCol += pal.glassTint * frostMicro;

    // 7. Whisper-soft distant falling rain streaks outside (strictly modulated by city luminance)
    float cityLum = dot(cityBokeh, float3(0.2126, 0.7152, 0.0722));
    float outsideRain = EvalOutsideRainStreaks(gPos, rainAmt, cityLum);
    float3 streakTint = lerp(pal.skyHorizon, pal.neonA * 0.30 + pal.glassTint * 0.25, 0.45);
    bgCol += streakTint * outsideRain * (0.08 + 0.12 * (1.0 - mistAmt)) * glowGain;

    // 8. Raindrop Plano-Convex Refraction, Sharp Mini-City Focus, Meniscus & Specular!
    float3 col = bgCol;
    if (dropMask > 0.002) {
        // Distinguish real raindrop lenses (heroBoost) vs delicate frosted micro-beads (microWeight)
        float lensPower = saturate(heroBoost + (1.0 - microWeight) * 0.55);

        // Inverted convex lens refraction UV offset
        float refrAmp = lerp(0.018, 0.074, saturate(dropThickness)) * (0.55 + 0.65 * lensPower);
        float2 refrOff = float2(dropNormal.x / max(uAspect, 0.25), -dropNormal.y) * refrAmp;

        // Subtle optical chromatic dispersion inside hero raindrops
        float2 disp = refrOff * (0.045 * heroBoost);
        float2 uvR = clamp(texUV - refrOff - disp, 0.003, 0.997);
        float2 uvG = clamp(texUV - refrOff,        0.003, 0.997);
        float2 uvB = clamp(texUV - refrOff + disp, 0.003, 0.997);

        // Inside each raindrop, the curved lens sharpens the blurred cityscape with a tiny
        // 4-tap anti-aliased micro-filter so magnified window edges stay glassy & smooth!
        float sharpMix = saturate(0.20 + 0.70 * heroBoost + 0.20 * dropThickness);
        float2 aaStep = 0.75 / max(uOutputRes * 0.5, float2(1.0, 1.0));
        float3 sharpR = 0.5 * (tCitySharp.Sample(sLinear, clamp(uvR + aaStep, 0.003, 0.997)).rgb +
                               tCitySharp.Sample(sLinear, clamp(uvR - aaStep, 0.003, 0.997)).rgb);
        float3 sharpG = 0.5 * (tCitySharp.Sample(sLinear, clamp(uvG + float2(aaStep.x, -aaStep.y), 0.003, 0.997)).rgb +
                               tCitySharp.Sample(sLinear, clamp(uvG - float2(aaStep.x, -aaStep.y), 0.003, 0.997)).rgb);
        float3 sharpB = 0.5 * (tCitySharp.Sample(sLinear, clamp(uvB + aaStep, 0.003, 0.997)).rgb +
                               tCitySharp.Sample(sLinear, clamp(uvB - aaStep, 0.003, 0.997)).rgb);
        float3 sharpSample = float3(sharpR.r, sharpG.g, sharpB.b);
        float3 bokehSample = float3(
            tCityBokeh.Sample(sLinear, uvR).r,
            tCityBokeh.Sample(sLinear, uvG).g,
            tCityBokeh.Sample(sLinear, uvB).b
        );

        float3 refracted = lerp(bokehSample, sharpSample, sharpMix) * lerp(1.03, 1.24, heroBoost);

        float n2Sq = dot(dropNormal, dropNormal);
        float3 N = normalize(float3(dropNormal.x, dropNormal.y, sqrt(max(0.08, 1.0 - min(n2Sq, 0.92)))));
        float3 V = float3(0.0, 0.0, 1.0);
        float fresnel = pow(1.0 - saturate(dot(N, V)), 3.4);

        // Contact meniscus shadow along lower/outer rim gives genuine 3D liquid depth
        float rimBand = smoothstep(0.58, 0.96, sqrt(min(n2Sq, 1.0)));
        float bottomBias = smoothstep(-0.30, 0.70, -dropNormal.y);
        float meniscusShadow = rimBand * (0.24 + 0.44 * bottomBias);
        refracted *= (1.0 - meniscusShadow * lerp(0.32, 0.84, lensPower));

        // Crisp upper sky specular glint (soft & restrained on micro-beads so sky stays dark!)
        float3 L1 = normalize(float3(-0.38, 0.68, 0.62));
        float3 H1 = normalize(L1 + V);
        float specTop = pow(saturate(dot(N, H1)), lerp(28.0, 72.0, heroBoost));
        float topGlintScale = lerp(0.08, 0.88, lensPower) * lerp(0.45, 1.0, saturate(0.25 + cityLum * 1.4));

        // Secondary bottom-rim neon catchlight
        float3 L2 = normalize(float3(0.32, -0.72, 0.58));
        float3 H2 = normalize(L2 + V);
        float specBot = pow(saturate(dot(N, H2)), 26.0);

        // Focused lower internal caustic crescent inside medium/hero drops
        float caustic = smoothstep(0.34, 0.88, -dropNormal.y) * (1.0 - rimBand * 0.65) * (0.14 + 0.36 * heroBoost) * lensPower;
        float3 localGlow = max(bokehSample, pal.hazeTint * 0.32);

        float3 dropCol = refracted;
        dropCol += pal.glassTint * (0.09 * fresnel * lensPower + specTop * topGlintScale);
        dropCol += (localGlow * 0.50 + pal.neonA * 0.14 + pal.neonC * 0.12) * specBot * 0.36 * lensPower * glowGain;
        dropCol += localGlow * caustic * 0.62;

        // Micro-beads blend gently into frosted glass rather than popping sharply over dark sky
        float finalAlpha = saturate(dropMask * lerp(0.52, 1.0, lensPower));
        col = lerp(bgCol, dropCol, finalAlpha);
    }

    // 9. Very subtle dark room edge depth at extreme viewport corners
    float cornerDark = smoothstep(0.88, 1.58, length(edgeDist));
    col *= (1.0 - cornerDark * 0.15);

    return float4(col, 1.0);
}

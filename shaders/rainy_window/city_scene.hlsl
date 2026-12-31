// city_scene.hlsl (Pass 1 — Moody Panoramic Night Cityscape)
// Renders a deeply atmospheric rainy midnight skyline: dark architectural
// tower silhouettes, selective glowing apartment/office windows, vertical neon
// signs, sparse boulevard streetlamps, wet-asphalt vertical reflections, and
// gliding headlights/taillights — calibrated with rich dark negative space so
// bokeh glows like jewels and desktop icons stay effortlessly readable.

#include "common.hlsli"

// Evaluates one depth layer of architectural skyscrapers at panoramic coord (px, py)
void EvalSkylineLayer(float px, float py, float colWidth, float heightScale, float seedOffset,
                      float depthFog, MoodPalette pal, float glowGain,
                      inout float3 col) {
    float colIdx = floor(px / colWidth);
    float localX = frac(px / colWidth);

    float h0 = hash11(colIdx * 13.71 + seedOffset);
    float h1 = hash11(colIdx * 29.13 + seedOffset + 7.3);
    float h2 = hash11(colIdx * 53.97 + seedOffset + 19.1);

    // Generous breathing gaps between buildings
    float gapPad = 0.06 + 0.08 * h1;
    if (localX < gapPad || localX > 1.0 - gapPad) return;

    float skylineWave = 0.70 + 0.30 * sin(colIdx * 0.41 + seedOffset) * cos(colIdx * 0.23 - seedOffset * 0.4);
    float bHeight = (0.07 + pow(h0, 1.45) * 0.38) * heightScale * skylineWave;

    float innerX = (localX - gapPad) / max(1.0 - 2.0 * gapPad, 0.01);
    if (py > bHeight * 0.76 && h2 > 0.42) {
        if (innerX < 0.20 || innerX > 0.80) return;
    }

    if (py < 0.0 || py > bHeight) return;

    // Deep moody rainy building silhouette (darker than sky haze for crisp architectural depth)
    float3 bldgCol = lerp(pal.skyZenith * 0.45, pal.skyMid * 0.58, depthFog);
    bldgCol += pal.hazeTint * exp(-max(py, 0.0) * 12.0) * 0.10 * glowGain;

    // Selective recessed apartment & office window lights (sparse & cozy, never noisy)
    float winCols = floor(4.0 + h2 * 4.0);
    float winRows = floor(12.0 + h1 * 14.0);
    float wx = innerX * winCols;
    float wy = (py / max(heightScale, 0.1)) * winRows;

    float2 wCell = floor(float2(wx, wy));
    float2 wFrac = frac(float2(wx, wy));

    float marginMask = step(0.10, innerX) * step(innerX, 0.90) * step(py, bHeight - 0.016);
    float floorLit = hash12(float2(colIdx + seedOffset, wCell.y * 1.37));
    float roomLit  = hash12(wCell + float2(colIdx * 7.1, seedOffset * 3.1));
    float lit = step(0.64, floorLit) * step(0.54, roomLit) * marginMask;

    float pane = smoothstep(0.18, 0.30, wFrac.x) * (1.0 - smoothstep(0.70, 0.82, wFrac.x)) *
                 smoothstep(0.24, 0.38, wFrac.y) * (1.0 - smoothstep(0.66, 0.80, wFrac.y));

    float wHue = hash12(wCell * 2.1 + float2(colIdx, seedOffset));
    float3 winCol = lerp(pal.neonC, PickNeonColor(pal, wHue), step(0.68, wHue) * 0.82);
    float twinkle = 0.88 + 0.12 * sin(uTime * (0.35 + 0.5 * wHue) + wHue * 40.0);
    bldgCol += winCol * lit * pane * twinkle * lerp(0.82, 0.28, depthFog) * glowGain;

    // Selective glowing vertical neon sign accents (narrow vertical bars, never wide horizontal blocks)
    if (depthFog < 0.55 && h1 > 0.62) {
        float signX = (h2 > 0.5) ? 0.22 : 0.78;
        float signY0 = bHeight * (0.18 + 0.24 * h2);
        float signY1 = signY0 + bHeight * (0.18 + 0.16 * h0);
        if (py > signY0 && py < signY1 && abs(innerX - signX) < 0.065) {
            float3 sCol = PickNeonColor(pal, frac(h0 * 3.7 + h1 * 1.9));
            float pulse = 0.88 + 0.12 * sin(uTime * 0.9 + colIdx * 2.3);
            float edgeSoft = 1.0 - smoothstep(0.02, 0.065, abs(innerX - signX));
            bldgCol += sCol * 1.15 * edgeSoft * pulse * glowGain * (1.0 - depthFog * 0.45);
        }
    }

    // Subtle rooftop beacon point (soft circular point, not blocky)
    if (depthFog < 0.50 && h0 > 0.76) {
        float2 bDist = float2((innerX - 0.5) * colWidth, py - (bHeight - 0.008));
        float ptGlow = exp(-dot(bDist, bDist) * 14000.0);
        float blink = 0.35 + 0.65 * pow(0.5 + 0.5 * sin(uTime * 1.5 + colIdx * 3.1), 4.0);
        bldgCol += pal.taillight * 1.2 * ptGlow * blink * glowGain;
    }

    bldgCol = lerp(bldgCol, pal.skyMid * 0.65, depthFog * 0.35);
    col = bldgCol;
}

// Sparse gliding distant traffic headlights & taillights along wet avenue lanes
float3 EvalTrafficLane(float px, float py, float laneY, float speed, float density,
                       float seed, float3 lightCol, float radiusY, float glowGain) {
    float dy = (py - laneY) / max(radiusY, 0.002);
    if (abs(dy) > 3.2) return float3(0.0, 0.0, 0.0);

    float moveX = px - uTime * speed;
    float spacing = 1.0 / max(density, 0.1);
    float cell = floor(moveX / spacing);
    float fx = frac(moveX / spacing) - 0.5;

    float h = hash11(cell * 17.31 + seed);
    if (h < 0.54) return float3(0.0, 0.0, 0.0);

    float jitter = (hash11(cell * 31.7 + seed) - 0.5) * 0.42;
    float dx = (fx - jitter) * spacing / max(radiusY * 1.35, 0.004);

    float d1 = length(float2(dx - 0.58, dy));
    float d2 = length(float2(dx + 0.58, dy));
    float glow = exp(-d1 * d1 * 2.6) + exp(-d2 * d2 * 2.6);
    float refl = exp(-dx * dx * 0.55) * exp(-max(-(py - laneY), 0.0) * 28.0) * step(py, laneY) * 0.28;
    return lightCol * (glow * 0.85 + refl) * glowGain;
}

float4 PSMain(VSOut inp) : SV_TARGET {
    float2 uv = inp.uv;
    MoodPalette pal = GetMoodPalette(uMood);
    float glowGain = GetCityGlowGain(uCityGlow);

    float hUnits = GetGlassHeightUnits(uAspect);
    float px = (uv.x - 0.5) * uAspect * hUnits;
    float py = uv.y - uHorizonY;

    // 1. Deep dark velvety rainy night sky (ideal calm backdrop for desktop icons)
    float skyY = saturate(py / max(1.0 - uHorizonY, 0.2));
    float3 col = lerp(pal.skyHorizon * 0.72, pal.skyMid * 0.78, smoothstep(0.0, 0.28, skyY));
    col = lerp(col, pal.skyZenith * 0.82, smoothstep(0.20, 0.76, skyY));

    // Subtle dark rolling rain clouds catching faint distant city glow near horizon
    float2 cloudP = float2(px * 0.85 + uTime * 0.007, skyY * 2.4 - uTime * 0.002);
    float clouds = fbm4(cloudP);
    float cloudBand = smoothstep(0.36, 0.80, clouds) * exp(-skyY * 2.8);
    col += pal.hazeTint * cloudBand * 0.14 * glowGain;

    // Controlled soft atmospheric horizon mist (never a bright white stripe!)
    float horzGlow = exp(-abs(py) * 10.5);
    col += pal.hazeTint * horzGlow * 0.16 * glowGain;

    // 2. Three parallax architectural skyline layers
    if (py >= -0.01) {
        EvalSkylineLayer(px + 2.40, py, 0.155, 1.00, 11.0, 0.78, pal, glowGain, col);
        EvalSkylineLayer(px - 0.75, py, 0.205, 0.82, 37.0, 0.42, pal, glowGain, col);
        EvalSkylineLayer(px + 0.30, py, 0.275, 0.62, 73.0, 0.14, pal, glowGain, col);
    }

    // 3. Wet rain-slicked avenue & fragmented wet-asphalt neon reflections below horizon
    if (py < 0.020) {
        float below = saturate(-py / max(uHorizonY, 0.15));
        float3 street = lerp(pal.skyMid * 0.32, pal.streetBase * 0.80, smoothstep(0.0, 0.48, below));

        // Broken horizontal rain-puddle wave mask for authentic wet-asphalt light reflections
        float puddleWave = valueNoise2D(float2(px * 8.5, py * 44.0 + uTime * 0.55)) * 0.55 +
                           valueNoise2D(float2(px * 19.0 - uTime * 0.2, py * 92.0)) * 0.45;
        float wetBreakup = smoothstep(0.24, 0.80, puddleWave);

        // Straight vertical wet-asphalt reflection columns broken horizontally by rain-rippled puddles
        [unroll]
        for (int i = 0; i < 3; ++i) {
            float fi = (float)i;
            float freq = 5.4 + fi * 4.1;
            float id = floor(px * freq + fi * 13.7);
            float lx = frac(px * freq + fi * 13.7) - 0.5;
            float rh = hash11(id * 19.3 + fi * 7.1);
            if (rh > 0.56) {
                float width = (0.055 + 0.080 * hash11(id * 5.7 + fi)) * (1.0 + below * 0.55);
                // Subtle high-frequency micro-shimmer instead of wide S-curve squiggles
                float microShift = (valueNoise2D(float2(id * 3.7, py * 120.0 + uTime * 1.4)) - 0.5) * 0.018;
                float streak = exp(-pow((lx + microShift) / width, 2.0) * 3.2);
                float fadeY = exp(-below * (2.0 + 2.4 * rh)) * smoothstep(0.0, 0.05, below);
                float3 rCol = PickNeonColor(pal, frac(rh * 2.71 + fi * 0.33));
                street += rCol * streak * fadeY * (0.18 + 0.82 * wetBreakup) * (0.18 + 0.14 * rh) * glowGain;
            }
        }

        // Sparse crisp circular streetlamps staggered in depth (exact 28.0 / 2.4 = 11.67 aspect parity!)
        float lampCell = floor(px * 2.4);
        float lampFx = frac(px * 2.4) - 0.5;
        float lh = hash11(lampCell * 41.2);
        if (lh > 0.56) {
            float lampJitX = (hash11(lampCell * 17.9) - 0.5) * 0.42;
            float lampDepth = 0.014 + hash11(lampCell * 23.1) * 0.044;
            float lampD = length(float2((lampFx - lampJitX) * 11.67, (py + lampDepth) * 28.0));
            float3 lampCol = (lh > 0.78) ? pal.neonA : pal.neonC;
            street += lampCol * exp(-lampD * lampD * 3.2) * 0.62 * glowGain;
        }

        // Gliding multi-lane traffic headlights & taillights
        street += EvalTrafficLane(px, py, -0.062,  0.048, 1.7, 101.0, pal.headlight, 0.010, glowGain);
        street += EvalTrafficLane(px, py, -0.102, -0.042, 1.5, 211.0, pal.taillight, 0.012, glowGain);
        street += EvalTrafficLane(px, py, -0.172,  0.068, 1.2, 307.0, pal.headlight, 0.015, glowGain);
        street += EvalTrafficLane(px, py, -0.232, -0.060, 1.1, 419.0, pal.taillight, 0.018, glowGain);

        float blendMask = smoothstep(0.016, -0.012, py);
        col = lerp(col, street, blendMask);
    }

    return float4(col, 1.0);
}

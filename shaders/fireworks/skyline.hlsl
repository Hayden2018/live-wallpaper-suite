// shaders/fireworks/skyline.hlsl
// Midnight starry sky, dynamic firework sky-scatter & rim-lighting,
// 3 unmistakable iconic skylines (Sydney, Hong Kong, Paris), and animated
// harbor/Seine water reflections.

#include "common.hlsli"

VSQuadOut VSFullscreen(uint vid : SV_VertexID) {
    VSQuadOut o;
    float2 pos = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    o.pos = float4(pos, 0.0, 1.0);
    o.uv  = float2(pos.x * 0.5 + 0.5, 0.5 - pos.y * 0.5);
    return o;
}

// =========================================================================
// Procedural Twinkling Starfield (calm dark upper sky for desktop icons)
// =========================================================================
float3 EvalStarfield(float2 wp, float time, float starDensity, float horizonFade) {
    if (starDensity <= 0.005 || wp.y < 0.05) return float3(0.0, 0.0, 0.0);

    float3 stars = float3(0.0, 0.0, 0.0);
    // 2 crisp non-overlapping grid scales
    [unroll]
    for (int layer = 0; layer < 2; ++layer) {
        float scale = (layer == 0) ? 26.0 : 48.0;
        float2 p = wp * scale + float2(layer * 17.3, layer * 9.1);
        float2 cell = floor(p);
        float2 f = frac(p) - 0.5;
        float2 rnd = Hash22(cell + float2(layer * 53.0, 11.0));
        float existThresh = lerp(0.992, (layer == 0) ? 0.905 : 0.875, starDensity);
        if (rnd.x > existThresh) {
            float2 off = (rnd - 0.5) * 0.62;
            float d = length(f - off);
            float size = (layer == 0) ? (0.042 + 0.025 * Hash11(rnd.y * 91.7)) : 0.032;
            float core = exp(-(d * d) / max(1e-5, size * size));
            float tw = 0.72 + 0.28 * sin(time * (1.8 + rnd.y * 3.4) + rnd.x * 62.8);
            float tintRnd = Hash11(cell.x * 13.7 + cell.y * 31.3 + layer * 7.0);
            float3 col = lerp(float3(0.76, 0.86, 1.0), float3(1.0, 0.90, 0.74), tintRnd);
            float bright = (layer == 0) ? 0.95 : 0.52;
            stars += col * core * tw * bright;
        }
    }
    return stars * smoothstep(0.06, 0.34, wp.y) * horizonFade;
}

// =========================================================================
// Shared Procedural City Background Block Helper
// =========================================================================
void EvalCityTowerBand(float2 wp, float bandSeed, float colW, float minH, float maxH,
                       float xMin, float xMax, float skipMin, float skipMax,
                       float time, float glow, float3 flashCol, float3 warmTint, float3 coolTint,
                       bool allowSpires, inout float mask, inout float3 col) {
    if (wp.x < xMin || wp.x > xMax || wp.y < 0.0 || wp.y > maxH + 0.06) return;
    if (wp.x > skipMin && wp.x < skipMax) return;

    float id = floor(wp.x / colW);
    float lx = frac(wp.x / colW);
    float r1 = Hash11(id * 17.31 + bandSeed);
    float r2 = Hash11(id * 37.91 + bandSeed * 2.3);
    float r3 = Hash11(id * 71.13 + bandSeed * 3.7);

    float padL = 0.04 + 0.09 * r2;
    float padR = 0.04 + 0.09 * r3;
    if (lx < padL || lx > 1.0 - padR) return;

    float edgeTaper = 1.0 - 0.32 * smoothstep(0.90, 2.35, abs(wp.x));
    float bH = lerp(minH, maxH, pow(r1, 1.20)) * edgeTaper;

    float roofH = bH;
    bool inSpire = false;
    if (allowSpires && r2 > 0.72 && abs(lx - 0.5) < 0.22) {
        roofH = bH + 0.020 * r3;
    }
    if (allowSpires && r3 > 0.84 && abs(lx - 0.5) < 0.026 && wp.y < bH + 0.052) {
        inSpire = true;
    }

    if (wp.y <= roofH || inSpire) {
        float uFace = (lx - padL) / max(0.05, 1.0 - padL - padR);
        // Subtle 3D side-facade shading so towers feel volumetric, not flat cards
        float sideShade = lerp(0.74, 1.05, smoothstep(0.15, 0.85, uFace));
        float vertGrad  = 0.70 + 0.35 * smoothstep(0.0, max(0.04, bH), wp.y);
        float3 baseSil  = float3(0.011, 0.015, 0.026) * sideShade * vertGrad
                        + flashCol * (0.045 + 0.055 * smoothstep(0.0, max(0.04, bH), wp.y));
        float rim = smoothstep(0.010, 0.0, abs(wp.y - roofH)) * 0.24;
        baseSil += flashCol * rim;

        if (!inSpire) {
            float cols = 4.0 + floor(r2 * 5.0);
            float2 wGrid = float2(uFace * cols, wp.y * 135.0);
            float2 wId = floor(wGrid);
            float2 wF  = frac(wGrid);
            float wMask = step(0.28, wF.x) * step(wF.x, 0.74) * step(0.34, wF.y) * step(wF.y, 0.72);
            float wLit = Hash21(wId + float2(id * 19.0, bandSeed * 7.0));
            float floorBand = step(0.34, Hash11(wId.y * 7.3 + id * 3.1));
            float litOn = step(0.58, wLit) * (0.35 + 0.65 * floorBand) * step(wp.y, bH - 0.006);
            float twinkle = 0.90 + 0.10 * sin(time * 0.8 + wLit * 45.0);
            float3 wCol = lerp(warmTint, coolTint, step(0.65, Hash21(wId * 2.1 + id)));
            baseSil += wCol * wMask * litOn * twinkle * glow * 0.68;

            if (allowSpires && r2 > 0.64 && wp.y > bH - 0.0045 && wp.y <= bH) {
                baseSil += lerp(warmTint, coolTint, r3) * glow * 0.36;
            }
        } else {
            float tipD = length(float2((lx - 0.5) * colW, wp.y - (bH + 0.050)));
            float blink = 0.45 + 0.55 * sin(time * 2.6 + id * 4.1);
            baseSil += float3(1.4, 0.14, 0.10) * smoothstep(0.006, 0.001, tipD) * blink * (0.4 + 0.6 * glow);
        }

        // Subtle warm waterfront promenade ambient bounce at street level
        baseSil += warmTint * exp(-wp.y * 70.0) * 0.08 * glow;

        mask = 1.0;
        col = baseSil;
    }
}

// =========================================================================
// CITY 0: SYDNEY (Harbour Bridge + Opera House + Circular Quay CBD)
// =========================================================================
void EvalSydney(float2 wp, float time, float glow, float3 flashCol, out float mask, out float3 col) {
    mask = 0.0;
    col = float3(0.0, 0.0, 0.0);

    // 1. Background Circular Quay & North Shore CBD skyline
    EvalCityTowerBand(wp, 11.0, 0.058, 0.045, 0.215, -2.6, 2.6, -9.0, -9.0,
                      time, glow, flashCol, float3(1.0, 0.78, 0.46), float3(0.58, 0.82, 1.0), true, mask, col);

    // Sydney Tower Eye (iconic golden turret & spire at x = +0.76)
    {
        float tx = wp.x - 0.76;
        if (abs(tx) < 0.045 && wp.y > 0.0 && wp.y < 0.34) {
            float shaft = step(abs(tx), 0.0055) * step(wp.y, 0.265);
            float turret = smoothstep(0.021, 0.017, length(float2(tx, (wp.y - 0.258) * 1.65)));
            float spire = step(abs(tx), 0.0022) * step(0.265, wp.y) * step(wp.y, 0.335);
            float m = max(max(shaft, turret), spire);
            if (m > 0.5) {
                mask = 1.0;
                col = float3(0.018, 0.023, 0.036) + flashCol * 0.08;
                col += float3(1.0, 0.78, 0.38) * turret * glow * 0.85;
            }
        }
    }

    // 2. Iconic SYDNEY HARBOUR BRIDGE (hero left-center: x in [-0.66, +0.16])
    {
        float bx = wp.x + 0.23; // centered at x = -0.23
        float halfSpan = 0.295;
        float t = bx / halfSpan; // [-1..+1] across main steel arch

        // Monumental twin granite pylons flanking both ends of the arch
        float pylonX = abs(abs(bx) - (halfSpan + 0.030));
        if (pylonX < 0.032 && wp.y >= 0.0 && wp.y < 0.215) {
            float taper = lerp(0.030, 0.022, saturate(wp.y / 0.215));
            if (pylonX < taper) {
                mask = 1.0;
                float stoneLit = smoothstep(0.02, 0.19, wp.y) * 0.12 * glow;
                col = float3(0.028, 0.031, 0.042) + float3(0.95, 0.74, 0.45) * stoneLit + flashCol * 0.12;
                // Pylon upper arched niche accents
                if (wp.y > 0.155 && wp.y < 0.188 && pylonX < 0.010) {
                    col *= 0.62;
                }
                // Warm floodlight crown at top of granite pylon
                col += float3(1.0, 0.76, 0.44) * smoothstep(0.018, 0.0, abs(wp.y - 0.195)) * 0.22 * glow;
            }
        }

        // Approach roadway deck outside pylons
        if (abs(bx) > halfSpan + 0.030 && abs(bx) < 0.56 && abs(wp.y - 0.095) < 0.0085) {
            mask = 1.0;
            col = float3(0.018, 0.022, 0.034) + flashCol * 0.07;
            float lamp = smoothstep(0.005, 0.001, abs(frac(bx * 24.0) - 0.5) * 0.04) * step(abs(wp.y - 0.100), 0.0035);
            col += float3(1.0, 0.80, 0.42) * lamp * glow * 1.1;
        }

        // Main parabolic coat-hanger steel arch + Warren lattice truss + vertical hangers
        if (abs(t) <= 1.01 && wp.y >= 0.082 && wp.y <= 0.345) {
            float t2 = t * t;
            float yLower = 0.092 + 0.152 * max(0.0, 1.0 - t2);
            float yUpper = 0.132 + 0.192 * max(0.0, 1.0 - t2);
            float yDeck  = 0.095;

            float dLower = abs(wp.y - yLower);
            float dUpper = abs(wp.y - yUpper);
            float dDeck  = abs(wp.y - yDeck);

            float steel = 0.0;
            // Thick upper & lower arch ribs
            steel = max(steel, smoothstep(0.0068, 0.0032, dLower));
            steel = max(steel, smoothstep(0.0072, 0.0034, dUpper));
            steel = max(steel, smoothstep(0.0085, 0.0045, dDeck));

            // Crisp diagonal Warren truss struts between upper & lower arch chords
            if (wp.y > yLower - 0.003 && wp.y < yUpper + 0.003) {
                float uTruss = (bx + halfSpan) * 28.0;
                float vTruss = (wp.y - yLower) / max(0.015, yUpper - yLower);
                float diag1 = abs(frac(uTruss + vTruss) - 0.5);
                float diag2 = abs(frac(uTruss - vTruss) - 0.5);
                float vertP = abs(frac(uTruss) - 0.5);
                float truss = max(smoothstep(0.085, 0.035, min(diag1, diag2)), smoothstep(0.075, 0.030, vertP));
                steel = max(steel, truss * 0.92);
            }

            // Vertical steel suspension hanger cables from lower arch down to roadway deck
            if (wp.y > yDeck && wp.y < yLower) {
                float hang = abs(frac((bx + halfSpan) * 28.0) - 0.5);
                steel = max(steel, smoothstep(0.060, 0.022, hang) * 0.85);
            }

            if (steel > 0.25) {
                mask = max(mask, steel);
                float3 steelCol = float3(0.024, 0.030, 0.044) + flashCol * (0.28 + 0.22 * smoothstep(0.10, 0.30, wp.y));
                // Warm golden string lights along deck + festive New Year arch accent glow
                float deckLights = smoothstep(0.006, 0.001, dDeck) * (0.45 + 0.55 * smoothstep(0.22, 0.04, abs(frac(bx * 36.0) - 0.5)));
                float archGlow = smoothstep(0.007, 0.001, dUpper) * 0.35 + smoothstep(0.007, 0.001, dLower) * 0.28;
                steelCol += float3(1.0, 0.82, 0.48) * deckLights * glow * 0.95;
                steelCol += lerp(float3(0.85, 0.90, 1.0), flashCol + float3(0.3, 0.25, 0.2), 0.55) * archGlow * (0.35 + 0.65 * glow);
                col = lerp(col, steelCol, saturate(steel));
            }
        }
    }

    // 3. Iconic SYDNEY OPERA HOUSE (hero center-right: x in [+0.13, +0.58])
    {
        // Bennelong Point waterfront podium
        if (wp.x > 0.125 && wp.x < 0.585 && wp.y >= 0.0 && wp.y < 0.030) {
            mask = 1.0;
            col = float3(0.026, 0.030, 0.042) + flashCol * 0.09;
            float walkL = smoothstep(0.004, 0.001, abs(wp.y - 0.024)) * smoothstep(0.18, 0.03, abs(frac(wp.x * 38.0) - 0.5));
            col += float3(1.0, 0.78, 0.42) * walkL * glow * 1.15;
        }

        // 7 unmistakable overlapping billowing white ceramic shells!
        // Params: (baseX, baseY, height, leanDir)
        static const float4 sails[7] = {
            // Left small Bennelong Restaurant sail (leans left)
            float4(0.205, 0.026, 0.066, -1.0),
            // Concert Hall main cluster (3 iconic tall overlapping sails leaning right)
            float4(0.268, 0.028, 0.106,  1.0),
            float4(0.314, 0.028, 0.146,  1.0),
            float4(0.365, 0.028, 0.096, -1.0),
            // Joan Sutherland Theatre cluster (3 layered sails right)
            float4(0.428, 0.028, 0.098,  1.0),
            float4(0.468, 0.028, 0.128,  1.0),
            float4(0.514, 0.028, 0.084, -1.0)
        };

        [unroll]
        for (int i = 0; i < 7; ++i) {
            float4 s = sails[i];
            float dx = (wp.x - s.x) * sign(s.w); // +dx is toward pointed peak lean
            float dy = wp.y - s.y;
            float sailH = s.z;
            if (dy >= 0.0 && dy <= sailH * 1.02 && abs(dx) <= sailH * 0.95) {
                float hNorm = saturate(dy / sailH);
                float wScale = (i == 2 || i == 5) ? 0.66 : 0.62;
                float halfW = sailH * wScale;
                // Billowing curved spine on back edge, concave sweeping arch on open mouth edge!
                float xBack  = -halfW * pow(max(0.0, 1.0 - hNorm), 0.58) + halfW * 0.30 * hNorm;
                float xFront =  halfW * 0.54 * pow(max(0.0, 1.0 - hNorm), 1.15) + halfW * 0.30 * hNorm;

                if (dx >= xBack && dx <= xFront) {
                    float uSail = saturate((dx - xBack) / max(0.004, xFront - xBack));
                    // Open warm amber glass window mouth tucked under front lower arch
                    bool inGlass = (uSail > 0.68 && hNorm < 0.46 * (1.0 - (uSail - 0.68) * 1.9));
                    float3 sailCol;
                    if (inGlass) {
                        float mullion = smoothstep(0.08, 0.22, abs(frac(uSail * 18.0) - 0.5));
                        float depthFade = smoothstep(0.0, 0.40, hNorm);
                        sailCol = float3(0.85, 0.56, 0.24) * (0.20 + 0.36 * glow) * (0.45 + 0.55 * mullion) * (0.65 + 0.35 * depthFade);
                    } else {
                        // Sculpted ceramic tile shell shading + subtle ribs + warm floodlight + firework sheen
                        float ribShade = 0.70 + 0.30 * sin(uSail * PI);
                        float tileRibs = 0.94 + 0.06 * sin(hNorm * 44.0 - uSail * 10.0);
                        float topLit = smoothstep(0.08, 0.95, hNorm);
                        float edgeCrest = smoothstep(0.12, 0.0, uSail) + smoothstep(0.88, 1.0, uSail) * 0.45;
                        float3 ivory = float3(0.28, 0.27, 0.26) * (0.42 + 0.78 * glow) * ribShade * tileRibs;
                        sailCol = ivory * (0.58 + 0.50 * topLit) + flashCol * (0.26 + 0.34 * topLit + 0.30 * edgeCrest);
                        sailCol *= (0.72 + 0.28 * smoothstep(0.0, 0.24, uSail));
                    }
                    mask = 1.0;
                    col = sailCol;
                }
            }
        }
    }
}

// =========================================================================
// CITY 1: HONG KONG (Victoria Peak + Bank of China + Two IFC + HKCEC)
// =========================================================================
void EvalHongKong(float2 wp, float time, float glow, float3 flashCol, out float mask, out float3 col) {
    mask = 0.0;
    col = float3(0.0, 0.0, 0.0);

    // 1. Victoria Peak dark mountain ridge behind Victoria Harbour
    float peakH = 0.175 + 0.075 * exp(-pow((wp.x + 0.08) * 1.45, 2.0))
                        + 0.055 * exp(-pow((wp.x - 0.68) * 1.35, 2.0))
                        + 0.042 * exp(-pow((wp.x + 0.95) * 1.25, 2.0))
                        + 0.014 * sin(wp.x * 6.5) * cos(wp.x * 2.7);
    if (wp.y >= 0.0 && wp.y < peakH) {
        mask = 1.0;
        col = float3(0.010, 0.015, 0.026) + flashCol * (0.025 + 0.03 * smoothstep(peakH - 0.04, peakH, wp.y));
        // Sparse twinkling Mid-Levels hillside apartment lights
        float2 mGrid = wp * float2(46.0, 80.0);
        float2 mId = floor(mGrid);
        float2 mF = frac(mGrid) - 0.5;
        float mR = Hash21(mId + 31.7);
        if (mR > 0.91 && wp.y < peakH - 0.025) {
            float d = length(mF);
            col += float3(1.0, 0.84, 0.56) * smoothstep(0.28, 0.05, d) * glow * 0.42;
        }
    }

    // 2. Dense gleaming Victoria Harbour skyline (panoramic across [-2.6, +2.6])
    EvalCityTowerBand(wp, 23.0, 0.052, 0.075, 0.275, -2.6, 2.6, -9.0, -9.0,
                      time, glow, flashCol, float3(1.0, 0.80, 0.46), float3(0.46, 0.86, 1.0), true, mask, col);

    // 3. Central Plaza (iconic triangular stepped spire at x = -0.44)
    {
        float cx = wp.x + 0.44;
        if (abs(cx) < 0.038 && wp.y >= 0.0 && wp.y < 0.39) {
            float w = (wp.y < 0.285) ? 0.034 : lerp(0.030, 0.002, saturate((wp.y - 0.285) / 0.055));
            bool spire = (wp.y >= 0.335 && wp.y < 0.388 && abs(cx) < 0.0024);
            if (abs(cx) < w || spire) {
                mask = 1.0;
                col = float3(0.018, 0.024, 0.040) + flashCol * 0.12;
                float win = step(0.32, frac(cx * 180.0)) * step(0.35, frac(wp.y * 155.0)) * step(wp.y, 0.282);
                col += float3(0.95, 0.84, 0.56) * win * glow * 0.48;
                // Glowing neon horizontal pyramid tiers
                if (wp.y > 0.282 && wp.y < 0.338) {
                    float tier = smoothstep(0.005, 0.001, abs(frac((wp.y - 0.282) * 58.0) - 0.5) * 0.018);
                    col += float3(1.0, 0.52, 0.72) * (0.28 + 0.72 * tier) * glow * 0.75;
                }
            }
        }
    }

    // 4. Iconic BANK OF CHINA TOWER (hero center-left: x = -0.18, height 0.37 + twin spires to 0.445)
    {
        float bx = wp.x + 0.18;
        if (abs(bx) < 0.052 && wp.y >= 0.0 && wp.y < 0.45) {
            // Stepped asymmetric prismatic heights across 4 quadrants
            float hMax = (bx < -0.016) ? 0.215 :
                         (bx <  0.000) ? 0.295 :
                         (bx <  0.018) ? 0.370 : 0.265;
            // Crisp 45-degree sloped glass roofs on each stepped quadrant!
            if (bx >= -0.042 && bx < -0.016) hMax = lerp(0.185, 0.220, saturate((bx + 0.042) / 0.026));
            if (bx >= -0.016 && bx <  0.000) hMax = lerp(0.268, 0.298, saturate((bx + 0.016) / 0.016));
            if (bx >=  0.000 && bx <  0.020) hMax = lerp(0.372, 0.332, saturate(bx / 0.020));
            if (bx >=  0.020 && bx <= 0.042) hMax = lerp(0.278, 0.238, saturate((bx - 0.020) / 0.022));

            bool inBody = (abs(bx) <= 0.042 && wp.y <= hMax);
            bool inSpire = (wp.y > 0.355 && wp.y < 0.445) && (abs(bx - 0.004) < 0.0022 || abs(bx - 0.014) < 0.0022);
            if (inBody || inSpire) {
                mask = 1.0;
                col = float3(0.016, 0.024, 0.040) + flashCol * 0.16;
                if (inBody) {
                    // Unmistakable glowing white/ice-cyan triangular X-bracing light strips!
                    float uB = (bx + 0.042) / 0.084; // 0..1 across tower width
                    float vB = wp.y / 0.084;
                    float d1 = abs(frac(uB + vB) - 0.5);
                    float d2 = abs(frac(uB - vB) - 0.5);
                    float vEdge = min(min(abs(uB), abs(uB - 1.0)), abs(uB - 0.5));
                    float hBand = abs(frac(vB) - 0.5);
                    float xLine = max(smoothstep(0.042, 0.012, min(d1, d2)),
                                      max(smoothstep(0.036, 0.010, vEdge), smoothstep(0.038, 0.010, hBand) * 0.72));
                    float roofTrim = smoothstep(0.006, 0.001, abs(wp.y - hMax));
                    float3 bocGlow = float3(0.84, 0.94, 1.0) * max(xLine, roofTrim) * (0.55 + 0.95 * glow);
                    col += bocGlow;
                }
            }
        }
    }

    // 5. Iconic TWO IFC (hero center-right: x = +0.16, height 0.42 with signature crown)
    {
        float ix = wp.x - 0.16;
        if (abs(ix) < 0.046 && wp.y >= 0.0 && wp.y < 0.425) {
            float halfW = lerp(0.041, 0.033, saturate(wp.y / 0.39));
            if (wp.y > 0.388) {
                // Iconic notched glass crown spikes
                float notch = step(0.18, frac((ix + halfW) / (2.0 * halfW) * 5.0));
                if (wp.y > 0.388 + 0.032 * notch) halfW = 0.0;
            }
            if (abs(ix) < halfW) {
                mask = 1.0;
                col = float3(0.018, 0.026, 0.042) + flashCol * 0.16;
                // Sleek vertical silver-cyan illuminated fins + refined crown (never washed out)
                float fin = smoothstep(0.16, 0.04, abs(frac(ix * 115.0) - 0.5));
                float horz = smoothstep(0.15, 0.04, abs(frac(wp.y * 95.0) - 0.5));
                float crownGlow = smoothstep(0.365, 0.418, wp.y) * (0.35 + 0.65 * fin);
                col += float3(0.62, 0.84, 1.0) * (fin * 0.24 + horz * 0.16 + crownGlow * 0.48) * (0.40 + 0.70 * glow);
            }
        }
    }

    // 6. Iconic ICC / Cheung Kong waterfront tower (x = +0.46, height 0.355)
    {
        float rx = wp.x - 0.46;
        if (abs(rx) < 0.040 && wp.y >= 0.0 && wp.y < 0.358) {
            float hw = lerp(0.038, 0.031, saturate(wp.y / 0.355));
            if (abs(rx) < hw) {
                mask = 1.0;
                col = float3(0.016, 0.023, 0.038) + flashCol * 0.12;
                float shimmer = 0.5 + 0.5 * sin(wp.y * 75.0 - time * 1.4 + rx * 40.0);
                float grid = step(0.30, frac(rx * 160.0)) * step(0.32, frac(wp.y * 145.0));
                col += lerp(float3(0.32, 0.82, 1.0), float3(1.0, 0.78, 0.42), shimmer) * grid * glow * 0.55;
            }
        }
    }

    // 7. Iconic HKCEC (sweeping gull-wing curved waterfront roof, x in [-0.05, +0.34])
    {
        float hx = wp.x - 0.02;
        if (hx > -0.14 && hx < 0.16 && wp.y >= 0.0 && wp.y < 0.085) {
            float t = (hx + 0.14) / 0.30; // 0..1 across sweeping roof
            float arch1 = 0.044 + 0.034 * sin(t * PI) + 0.008 * sin(t * TWO_PI);
            float arch2 = 0.028 + 0.024 * sin(saturate((t - 0.15) * 1.25) * PI);
            if (wp.y <= arch1) {
                mask = 1.0;
                col = float3(0.020, 0.026, 0.040) + flashCol * 0.14;
                float roofRim1 = smoothstep(0.006, 0.001, abs(wp.y - arch1));
                float roofRim2 = smoothstep(0.005, 0.001, abs(wp.y - arch2));
                float atrium = step(wp.y, arch2 - 0.005) * smoothstep(0.18, 0.05, abs(frac(hx * 75.0) - 0.5));
                col += float3(0.95, 0.90, 0.78) * (roofRim1 * 0.85 + roofRim2 * 0.55) * (0.4 + 0.7 * glow);
                col += float3(1.0, 0.74, 0.38) * atrium * glow * 0.55;
            }
        }
    }
}

// =========================================================================
// CITY 2: PARIS (Eiffel Tower + Arc de Triomphe + Haussmann & Seine Bridge)
// =========================================================================
void EvalParis(float2 wp, float time, float glow, float3 flashCol, out float mask, out float3 col) {
    mask = 0.0;
    col = float3(0.0, 0.0, 0.0);

    // 1. Uniform classic Haussmann Parisian 6-story mansard rooftops flanking left & right (no modern spires!)
    EvalCityTowerBand(wp, 47.0, 0.072, 0.052, 0.102, -2.6, 2.6, -0.14, 0.14,
                      time, glow, flashCol, float3(1.0, 0.76, 0.38), float3(0.96, 0.84, 0.62), false, mask, col);

    // 2. Iconic ARC DE TRIOMPHE (silhouetted on left rise at x = -0.43)
    {
        float ax = wp.x + 0.43;
        if (abs(ax) < 0.058 && wp.y >= 0.030 && wp.y < 0.145) {
            bool inArch = (abs(ax) < 0.020 && wp.y < 0.095) ||
                          (length(float2(ax, wp.y - 0.095)) < 0.020);
            if (!inArch) {
                mask = 1.0;
                float cornice = smoothstep(0.005, 0.001, abs(wp.y - 0.132)) + smoothstep(0.004, 0.001, abs(wp.y - 0.118));
                col = float3(0.032, 0.030, 0.038) + float3(1.0, 0.78, 0.44) * (0.14 + 0.38 * cornice) * glow + flashCol * 0.14;
            }
        }
    }

    // 3. Champ de Mars silhouetted riverside trees + Pont d'Iéna arched stone bridge along Seine
    {
        float treeH = 0.044 + 0.016 * sin(wp.x * 23.0) * cos(wp.x * 11.0) + 0.010 * sin(wp.x * 41.0);
        if (wp.y >= 0.022 && wp.y < treeH && abs(wp.x) > 0.11) {
            mask = 1.0;
            col = float3(0.012, 0.016, 0.024) + flashCol * 0.04;
        }

        // Seine stone embankment + arched bridge (y = 0 .. 0.028)
        if (wp.y >= 0.0 && wp.y < 0.028) {
            float archPeriod = frac(wp.x * 5.2 + 0.5) - 0.5;
            float archY = 0.018 * sqrt(max(0.0, 1.0 - pow(archPeriod * 2.35, 2.0)));
            if (wp.y >= archY) {
                mask = 1.0;
                col = float3(0.022, 0.024, 0.034) + flashCol * 0.08;
                // Warm vintage Parisian streetlamps along the Seine bridge
                float lampD = length(float2(archPeriod / 5.2, wp.y - 0.026));
                col += float3(1.0, 0.78, 0.36) * smoothstep(0.0085, 0.0015, lampD) * (0.55 + 0.95 * glow);
            }
        }
    }

    // 4. Iconic EIFFEL TOWER (hero center x = 0.0, height 0.485 + spire to 0.535!)
    {
        float ex = wp.x;
        float ey = wp.y;
        if (abs(ex) < 0.155 && ey >= 0.0 && ey <= 0.545) {
            float ax = abs(ex);
            float hNorm = saturate(ey / 0.485);
            // Authentic graceful exponential sweep of the Eiffel Tower legs -> narrow upper shaft
            float outerW = 0.122 * exp(-hNorm * 3.15) + 0.010 * (1.0 - hNorm * 0.55);
            // 1st deck (y=0.112), 2nd deck (y=0.222), 3rd summit deck (y=0.452) flare subtly
            float dDeck1 = abs(ey - 0.112);
            float dDeck2 = abs(ey - 0.222);
            float dDeck3 = abs(ey - 0.452);
            if (dDeck1 < 0.011) outerW = max(outerW, 0.068);
            if (dDeck2 < 0.009) outerW = max(outerW, 0.041);
            if (dDeck3 < 0.008) outerW = max(outerW, 0.0155);

            // Inner hollow cutouts: semicircular ground arch + lower central gap + middle gap
            bool inHole = false;
            // Semicircular ground arch between the four legs
            float archR = 0.066;
            if (ey < 0.098 && length(float2(ex * 0.98, (ey - 0.016) * 1.10)) < archR) {
                inHole = true;
            }
            // Inner window between 1st and 2nd observation decks
            if (ey > 0.123 && ey < 0.212 && ax < outerW * 0.44) {
                inHole = true;
            }

            bool inSpire = (ey > 0.478 && ey < 0.535 && ax < lerp(0.0045, 0.0014, saturate((ey - 0.478) / 0.057)));

            if ((ax <= outerW && ey <= 0.485 && !inHole) || inSpire) {
                // Iron X-lattice cutout texture inside the tower silhouette
                float uLat = ax / max(0.008, outerW);
                float latticeFreq = lerp(24.0, 52.0, hNorm);
                float diagA = abs(frac(ex * latticeFreq + ey * latticeFreq * 1.05) - 0.5);
                float diagB = abs(frac(ex * latticeFreq - ey * latticeFreq * 1.05) - 0.5);
                float ironBar = smoothstep(0.16, 0.05, min(diagA, diagB));
                float frameEdge = smoothstep(0.76, 0.94, uLat);
                float deckSolid = max(step(dDeck1, 0.011), max(step(dDeck2, 0.009), step(dDeck3, 0.008)));
                float solid = max(max(ironBar * 0.95, frameEdge), max(deckSolid, inSpire ? 1.0 : 0.0));

                if (solid > 0.18) {
                    mask = max(mask, saturate(solid));
                    // Signature warm golden-champagne Eiffel Tower night illumination!
                    float3 champagne = float3(1.05, 0.70, 0.26);
                    float3 ironBase  = float3(0.036, 0.024, 0.020) + champagne * (0.34 + 0.58 * glow) * (0.62 + 0.38 * (1.0 - uLat));
                    float deckGlow = smoothstep(0.014, 0.002, dDeck1) * 0.65 +
                                     smoothstep(0.012, 0.002, dDeck2) * 0.55 +
                                     smoothstep(0.010, 0.002, dDeck3) * 0.70;
                    ironBase += champagne * deckGlow * (0.45 + 0.75 * glow);
                    float2 spCell = floor(float2(ex * 125.0, ey * 125.0));
                    float spRnd = Hash21(spCell + 19.3);
                    float spPulse = pow(max(0.0, sin(time * 5.2 + spRnd * 80.0)), 14.0);
                    ironBase += float3(1.0, 0.94, 0.78) * step(0.84, spRnd) * spPulse * glow * 1.10;
                    // Gentle firework rim tint (never washes out Paris's iconic warm gold!)
                    ironBase += flashCol * (0.14 + 0.20 * frameEdge);
                    col = lerp(col, ironBase, saturate(solid));
                }
            }
        }
    }
}

void EvalCitySkyline(float2 wp, float cityId, float time, float glow, float3 flashCol,
                     out float mask, out float3 col) {
    if (cityId < 0.5) {
        EvalSydney(wp, time, glow, flashCol, mask, col);
    } else if (cityId < 1.5) {
        EvalHongKong(wp, time, glow, flashCol, mask, col);
    } else {
        EvalParis(wp, time, glow, flashCol, mask, col);
    }
}

// =========================================================================
// Main Pixel Shader: Sky + Stars + Skyline + Dynamic Flash + Water Reflection
// =========================================================================
float4 PSSkyline(VSQuadOut inp) : SV_TARGET {
    float2 wp = ScreenUVToWorld(inp.uv);
    float time = uResTime.z;
    float cityId = uViewInfo.z;
    float skylineGlow = uSettings.y;
    float starDensity = uSettings.z;

    // Accumulate refined, tight real-time firework flash lighting (velvety midnight sky stays crisp!)
    float3 skyFlash = float3(0.0, 0.0, 0.0);
    float3 rimFlash = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int i = 0; i < 8; ++i) {
        float inten = uFlashPos[i].z;
        if (inten > 0.001) {
            float2 fp = uFlashPos[i].xy;
            float rad = max(0.16, uFlashPos[i].w);
            float d = length(wp - fp);
            float fall = exp(-(d * d) / (rad * rad * 0.30));
            skyFlash += uFlashCol[i].rgb * inten * fall * 0.048;
            float dRim = length(float2(wp.x - fp.x, (max(0.0, wp.y) - fp.y) * 0.78));
            float rimFall = exp(-(dRim * dRim) / (rad * rad * 1.65));
            rimFlash += uFlashCol[i].rgb * inten * rimFall * 0.26;
        }
    }

    // Velvety dark midnight sky (calm upper sky for effortless desktop icon legibility!)
    float skyGrad = saturate(wp.y / 1.05);
    float3 zenithCol  = float3(0.005, 0.009, 0.022);
    float3 midSkyCol  = float3(0.011, 0.021, 0.048);
    float3 horizCol   = (cityId < 0.5) ? float3(0.032, 0.048, 0.088) :
                        (cityId < 1.5) ? float3(0.026, 0.052, 0.098) :
                                         float3(0.046, 0.038, 0.064);
    float3 skyCol = lerp(midSkyCol, zenithCol, pow(skyGrad, 0.72));
    float horizBand = exp(-max(0.0, wp.y) * 5.2);
    skyCol = lerp(skyCol, horizCol, horizBand * (0.42 + 0.58 * skylineGlow));

    // Subtle wispy high-altitude nocturnal clouds lit softly by fireworks
    if (wp.y > 0.0) {
        float cNoise = Fbm3(float2(wp.x * 1.45 + time * 0.012, wp.y * 2.8));
        float cloudMask = smoothstep(0.48, 0.82, cNoise) * smoothstep(0.02, 0.28, wp.y) * smoothstep(0.95, 0.35, wp.y);
        skyCol += (float3(0.010, 0.016, 0.030) + skyFlash * 0.95) * cloudMask * 0.45;
        skyCol += skyFlash * 0.24;

        // Paris Eiffel Tower delicate sweeping summit lighthouse beam
        if (cityId > 1.5) {
            float2 tip = float2(0.0, 0.462);
            float2 dv = wp - tip;
            float beamAng = sin(time * 0.55) * 0.55;
            float2 bDir = normalize(float2(cos(beamAng), sin(beamAng) * 0.24 + 0.12));
            float proj = dot(dv, bDir);
            float perp = abs(dv.x * (-bDir.y) + dv.y * bDir.x);
            float beam = smoothstep(0.008 + abs(proj) * 0.11, 0.0, perp) * exp(-abs(proj) * 2.35);
            skyCol += float3(1.0, 0.90, 0.70) * beam * 0.048 * (0.35 + 0.65 * skylineGlow);
        }

        // Crisp starfield in upper sky
        skyCol += EvalStarfield(wp, time, starDensity, 1.0 - horizBand * 0.65);

        // Foreground iconic skyline
        float cityMask = 0.0;
        float3 cityCol = float3(0.0, 0.0, 0.0);
        EvalCitySkyline(wp, cityId, time, skylineGlow, rimFlash, cityMask, cityCol);
        float3 outCol = lerp(skyCol, cityCol, saturate(cityMask));
        return float4(outCol, 1.0);
    } else {
        // =====================================================================
        // HARBOR / SEINE WATER SURFACE (wy < 0.0) — Organic Perspective Waves!
        // =====================================================================
        float depth = -wp.y;
        float distT = saturate(depth / 0.36);

        // Perspective-foreshortened multi-octave organic harbor ripples (ZERO uniform stripes!)
        float perspY = 1.0 / (depth + 0.035);
        float n1 = ValueNoise(float2(wp.x * 16.0 + time * 0.45, perspY * 1.15 - time * 1.10)) - 0.5;
        float n2 = ValueNoise(float2(wp.x * 38.0 - time * 0.65, perspY * 2.60 + time * 1.65)) - 0.5;
        float n3 = ValueNoise(float2(wp.x * 8.5  + time * 0.22, depth * 65.0 - time * 0.95)) - 0.5;
        float ripple = n1 * 0.55 + n2 * 0.30 + n3 * 0.15;

        float2 reflP = float2(wp.x + ripple * (0.008 + 0.026 * distT),
                              depth * 1.10 + ripple * (0.004 + 0.012 * distT));

        // Reflected sky + skyline
        float3 rSky = lerp(horizCol * (0.40 + 0.55 * skylineGlow), zenithCol, saturate(reflP.y * 1.25));
        float rMask = 0.0;
        float3 rCity = float3(0.0, 0.0, 0.0);
        EvalCitySkyline(reflP, cityId, time, skylineGlow, rimFlash, rMask, rCity);
        float3 reflCol = lerp(rSky, rCity * 1.08, saturate(rMask));

        // Shimmering broken vertical firework reflection columns on dark water!
        float3 fwRefl = float3(0.0, 0.0, 0.0);
        [unroll]
        for (int i = 0; i < 8; ++i) {
            float inten = uFlashPos[i].z;
            if (inten > 0.001) {
                float2 fp = uFlashPos[i].xy;
                float rad = max(0.16, uFlashPos[i].w);
                float dx = (wp.x - fp.x) + ripple * 0.032;
                float colWidth = rad * (0.30 + 0.42 * distT);
                float horizGlow = exp(-(dx * dx) / max(0.003, colWidth * colWidth));
                float vertFade = exp(-depth * (3.2 + 1.8 / max(0.25, fp.y)));
                float waveGlint = 0.42 + 0.58 * smoothstep(-0.18, 0.32, n1 + n2 * 0.7);
                fwRefl += uFlashCol[i].rgb * inten * horizGlow * vertFade * waveGlint * 0.38;
            }
        }

        // Deep dark harbor water absorption + organic capillary wave crest modulation
        float3 deepWater = float3(0.005, 0.010, 0.022);
        float fresnel = lerp(0.56, 0.28, distT);
        float3 waterCol = lerp(deepWater, reflCol, fresnel) + fwRefl;
        waterCol *= (0.82 + 0.28 * smoothstep(-0.25, 0.30, n1 * 0.6 + n2 * 0.4));
        // Thin glistening shoreline contact horizon line
        waterCol += (horizCol * 0.32 + rimFlash * 0.14) * exp(-depth * 95.0);

        return float4(waterCol, 1.0);
    }
}

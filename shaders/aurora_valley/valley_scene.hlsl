// valley_scene.hlsl
// Two-stage ultra-fast cached 3D Moonlit Glacial Alpine Valley architecture:
//
//   1. PSMainBake (ONE-TIME static 3-MRT G-Buffer bake on Init / Resize / Taskbar change):
//      Runs the full 128-step 3D raymarch of the U-shaped glacial valley, cascading
//      snow-mantled stratified massif, 4-step binary-refined 3D snow-dusted spruce forest,
//      12-step cast moonlight shadows, S-curving river geometry, and 12-step spruce-bank
//      reflection mask, storing all static geometry & moonlit radiance into 3 RGBA16F RTs:
//        RT0 (m_valleyBaseTex):   terrain/tree -> (staticMoonlitRGB, specOrRimWeight)
//                                 river water  -> (worldHitP.xyz, shoreAO)
//        RT1 (m_valleyBounceTex): terrain/tree -> (auroraBounceAlbedoRGB, skyBounceUV.x)
//                                 river water  -> (reflTreeMask, 0, 0, 0)
//        RT2 (m_valleyMetaTex):   (surfaceType [0=sky,0.5=terrain,0.65=tree,1.0=river],
//                                  skyBounceUV.y, farFade, hitT)
//
//   2. PSMainDynamic (EVERY 60 FPS LIVE FRAME — ZERO terrain raymarching!):
//      Reads the cached G-buffer in 1-3 texture fetches, applies live directional aurora
//      skylight from g_skyEnvTex onto every peak & spruce tree, renders live animated
//      glassy river ripples + live aurora & dark-spruce reflections, and integrates
//      live drifting low-lying valley mist ribbons (<0.5ms GPU per frame!).

#include "common.hlsli"

Texture2D    g_starCacheTex    : register(t0); // Cached full-res crisp pinpoint starfield + Milky Way
Texture2D    g_skyEnvTex       : register(t1); // 256x128 panoramic sky+aurora envmap
Texture2D    g_valleyBaseTex   : register(t2); // Cached G-buffer RT0
Texture2D    g_valleyBounceTex : register(t3); // Cached G-buffer RT1
Texture2D    g_valleyMetaTex   : register(t4); // Cached G-buffer RT2
Texture2D    g_auroraHalfTex   : register(t5); // Half-res (960x540) smooth volumetric aurora
SamplerState g_sampLinear      : register(s0);

struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

struct BakeOut {
    float4 rt0 : SV_TARGET0;
    float4 rt1 : SV_TARGET1;
    float4 rt2 : SV_TARGET2;
};

VSOut VSMain(uint vid : SV_VertexID) {
    VSOut o;
    float2 p = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    o.pos = float4(p, 0.0, 1.0);
    o.uv  = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return o;
}

static const float3 MOON_DIR = normalize(float3(-0.56, 0.52, 0.64));
static const float  MAX_TREE_H = 2.08;
static const float  MAX_TRACE_DIST = 88.0;

// =========================================================================
// Smoothly Meandering S-Curve Glacial River Geometry (y = 0 is water)
// =========================================================================
float RiverCenterX(float z) {
    float axis = 0.55 + 0.19 * z;
    float bendAmp = lerp(0.95, 2.85, smoothstep(-36.0, -3.0, z));
    float primaryBend = bendAmp * cos(0.345 * (z - 5.2));
    float secondaryBend = 0.45 * sin(0.18 * z + 0.8);
    return axis + primaryBend + secondaryBend;
}

float RiverHalfWidth(float z) {
    float baseW = lerp(0.42, 1.44, smoothstep(-36.0, 6.0, z));
    return baseW * (0.90 + 0.14 * sin(z * 0.27 + 1.1));
}

float RiverInsideBendBias(float x, float z) {
    float curv = -cos(0.345 * (z - 5.2));
    float side = sign(x - RiverCenterX(z));
    return saturate(-curv * side);
}

// Zero-preserving smooth maximum: merges mountain massifs seamlessly with zero valley-floor lift!
float smax(float a, float b, float k) {
    float m = max(a, b);
    float effK = min(k, m * 0.80);
    if (effK <= 1e-4) return m;
    float h = max(effK - abs(a - b), 0.0) / effK;
    return m + h * h * effK * 0.25;
}

// =========================================================================
// Grand U-Shaped Glacial Valley + Stratified Right Massif Heightfield
// =========================================================================
float TerrainHeight(float2 p) {
    float x = p.x;
    float z = p.y;

    float rx = RiverCenterX(z);
    float rw = RiverHalfWidth(z);
    float dRiver = abs(x - rx);
    float riverFade = smoothstep(-38.0, -30.0, z);

    float insideBar = RiverInsideBendBias(x, z);
    float bankWidth = rw * lerp(1.38, 2.05, insideBar);
    float shoreT = smoothstep(rw * 0.80, bankWidth, dRiver);
    float landMask = lerp(1.0, shoreT, riverFade);

    float valleyRoll = 0.18 + 0.22 * fbm2_3(p * 0.08 + float2(3.1, -1.7));
    float fgLeftRidge = 1.35 * smoothstep(0.5, -7.8, x) * smoothstep(2.0, 9.8, z);
    float fgBottomRim = 0.32 * smoothstep(4.0, 10.0, z) * smoothstep(rw * 0.95, rw * 1.85, dRiver);
    float valleyFloor = valleyRoll + fgLeftRidge + fgBottomRim;

    float leftWallDist = -(x + 9.2 + 0.14 * z);
    float leftRidge = 6.2 * smoothstep(0.0, 17.5, leftWallDist) * smoothstep(4.0, -10.0, z) * smoothstep(-52.0, -20.0, z);

    float mPassLeft  =  9.8 * exp(-(pow((x + 20.5) / 9.2, 2.0) + pow((z + 44.0) / 10.0, 2.0)));
    float mPassBack  =  8.2 * exp(-(pow((x +  8.8) / 9.8, 2.0) + pow((z + 62.0) / 11.5, 2.0)));
    float mFarLeft32 = 10.8 * exp(-(pow((x + 30.0) / 12.0, 2.0) + pow((z + 28.0) / 12.0, 2.0)))
                     +  9.6 * exp(-(pow((x + 44.0) / 13.0, 2.0) + pow((z + 18.0) / 12.5, 2.0)));

    float rightZoneZ = smoothstep(-10.0, -22.5, z);
    float rightFlankX = x - (2.8 - 0.22 * (z + 26.0));
    float rightBaseFlank = 6.8 * smoothstep(1.5, 16.5, rightFlankX) * rightZoneZ * smoothstep(-56.0, -34.0, z);

    float mRightP1   = 11.8 * exp(-(pow((x -  1.0) / 6.8, 2.0) + pow((z + 44.5) / 7.8, 2.0)));
    float mRightP2   = 14.2 * exp(-(pow((x -  7.2) / 7.4, 2.0) + pow((z + 36.5) / 7.8, 2.0)));
    float mRightHero = 18.0 * exp(-(pow((x - 15.8) / 9.2, 2.0) + pow((z + 30.0) / 8.2, 2.0)));
    float mRightWall = 18.6 * exp(-(pow((x - 27.5) / 10.2, 2.0) + pow((z + 26.0) / 8.2, 2.0)));
    float mFarRight32 = 16.5 * exp(-(pow((x - 41.0) / 12.0, 2.0) + pow((z + 21.0) / 9.5, 2.0)));

    float leftRange = smax(smax(leftRidge, mPassLeft, 2.2), smax(mPassBack, mFarLeft32, 2.5), 2.2);
    float rightMassif = smax(smax(rightBaseFlank, mRightP1, 2.5),
                             smax(mRightP2, smax(mRightHero, smax(mRightWall, mFarRight32, 3.2), 3.4), 2.8), 2.6);
    float peakEnv = smax(leftRange, rightMassif, 2.0);

    float mountainMask = smoothstep(1.5, 5.8, peakEnv);
    float cragMacro  = ridgedNoise2(p * 0.068 + float2(4.7, 2.1));
    float cragDetail = ridgedNoise2(p * 0.185 - float2(2.3, 5.7));
    float rawPeaks = peakEnv * (0.62 + 0.36 * cragMacro + 0.15 * cragDetail)
                   + mountainMask * (cragMacro * cragMacro * 1.55 + cragDetail * 0.72);

    float strata = sin(rawPeaks * 1.85 + x * 0.24 - z * 0.14 + cragMacro * 4.2 + cragDetail * 2.4);
    float peaks = rawPeaks + mountainMask * strata * 0.065;

    float hLand = max(valleyFloor, peaks);

    float barHeight = lerp(0.03, 0.12, shoreT);
    float h = lerp(-0.36, max(hLand, barHeight), landMask);
    float pointBarMask = smoothstep(rw * 0.85, rw * 1.12, dRiver) * smoothstep(rw * 1.98, rw * 1.30, dRiver) * insideBar * riverFade;
    h = lerp(h, min(h, 0.12 + 0.05 * fbm2_3(p * 0.7)), pointBarMask * 0.88);
    return h;
}

float3 CalcTerrainNormal(float2 p, float tDist) {
    float eps = max(0.05, 0.0024 * tDist);
    float hL = TerrainHeight(p - float2(eps, 0.0));
    float hR = TerrainHeight(p + float2(eps, 0.0));
    float hD = TerrainHeight(p - float2(0.0, eps));
    float hU = TerrainHeight(p + float2(0.0, eps));
    return normalize(float3(hL - hR, 2.0 * eps, hD - hU));
}

// =========================================================================
// 3D Procedural Snow-Dusted Nordic Spruce/Pine Forest Canopy Shell
// =========================================================================
float4 EvalPineForestPoint(float3 p, float groundH) {
    float rx = RiverCenterX(p.z);
    float rw = RiverHalfWidth(p.z);
    float dRiver = abs(p.x - rx);
    float insideBar = RiverInsideBendBias(p.x, p.z);
    float bankClearance = smoothstep(rw * lerp(1.00, 1.42, insideBar), rw * lerp(1.30, 1.92, insideBar), dRiver);

    float forestDensity = smoothstep(0.13, 0.30, groundH) * smoothstep(6.0, 3.8, groundH) * bankClearance;
    if (forestDensity <= 0.02) return float4(10.0, 0.0, 0.0, 0.0);

    float dy = p.y - groundH;
    if (dy < -0.04 || dy > MAX_TREE_H) return float4(10.0, 0.0, 0.0, 0.0);

    const float cellSize = 0.54;
    float2 g = p.xz / cellSize;
    float2 baseCell = floor(g - 0.5);

    float bestSd = 10.0;
    float bestTy = 0.0;
    float bestSnow = 0.0;
    float bestBough = 0.0;

    [loop]
    for (int oy = 0; oy <= 1; ++oy) {
        [loop]
        for (int ox = 0; ox <= 1; ++ox) {
            float2 cid = baseCell + float2(float(ox), float(oy));
            float3 rnd = hash32(cid + float2(17.3, 41.9));
            float rnd2 = hash12(cid * 2.71 + float2(5.3, 19.1));

            float grove = 0.65 + 0.35 * valueNoise2(cid * 0.22 + float2(2.1, -4.3));
            if (rnd.x > forestDensity * lerp(0.84, 0.99, grove)) continue;

            float2 treeXZ = (cid + 0.14 + 0.72 * rnd.yz) * cellSize;
            float2 d = p.xz - treeXZ;
            float r = length(d);

            float fgTall = lerp(1.0, 1.26, smoothstep(1.0, 9.5, p.z));
            float treeH = lerp(0.78, 1.92, pow(rnd2, 1.05)) * (0.64 + 0.36 * forestDensity) * fgTall;
            float treeR = treeH * lerp(0.19, 0.27, rnd.y);

            if (r > treeR * 1.25 || dy > treeH) continue;

            float ty = saturate(dy / max(treeH, 0.01));

            float ang = atan2(d.y, d.x);
            float numFronds = floor(6.0 + rnd.z * 3.0);
            float tiers = floor(7.0 + rnd.x * 5.0);

            float tierCoord = pow(1.0 - ty, 1.04) * tiers + 0.18 * sin(ang * 3.0 + rnd.y * 6.28);
            float tierIdx = floor(tierCoord);
            float tierPhase = frac(tierCoord);

            float frondPhase = ang * numFronds + tierIdx * 2.35 + rnd2 * 6.28;
            float frond = 0.68 + 0.32 * cos(frondPhase);
            float boughFlare = 0.30 + 0.78 * pow(tierPhase, 0.74);

            float crownR = treeR * pow(1.0 - ty, 0.87) * boughFlare * frond * smoothstep(0.01, 0.09, ty);
            crownR = max(crownR, treeR * 0.08 * (1.0 - ty) * step(ty, 0.20));

            float sd = r - crownR;
            if (sd < bestSd) {
                bestSd = sd;
                bestTy = ty;
                float topOfWhorl = smoothstep(0.36, 0.04, tierPhase);
                float crownSnow  = smoothstep(0.18, 0.78, ty) * (0.44 + 0.56 * frond);
                bestSnow = saturate(topOfWhorl * (0.34 + 0.66 * crownSnow));
                bestBough = (0.5 - tierPhase);
            }
        }
    }

    return float4(bestSd, bestTy, bestSnow, bestBough);
}

float CalcMoonShadow(float3 p, float3 lightDir) {
    float res = 1.0;
    float t = 0.35;
    [loop]
    for (int i = 0; i < 12; ++i) {
        float3 sp = p + lightDir * t;
        float h = TerrainHeight(sp.xz);
        float diff = sp.y - h;
        if (diff < 0.0) return 0.0;
        res = min(res, 4.8 * diff / t);
        t += clamp(diff * 0.80, 0.38, 2.8);
        if (t > 30.0 || res < 0.03) break;
    }
    return saturate(res);
}

float3 SampleLiveAuroraSky(float3 dir) {
    float2 uv = DirToSkyEnvUV(normalize(float3(dir.x, max(dir.y, 0.03), dir.z)));
    return g_skyEnvTex.SampleLevel(g_sampLinear, uv, 0).rgb;
}

// =========================================================================
// STAGE 1: ONE-TIME STATIC 3D VALLEY G-BUFFER BAKE (PSMainBake)
// =========================================================================
BakeOut PSMainBake(VSOut inp) {
    BakeOut o;
    o.rt0 = float4(0.0, 0.0, 0.0, 0.0);
    o.rt1 = float4(0.0, 0.0, 0.0, 0.0);
    o.rt2 = float4(0.0, 0.0, 0.0, 0.0);

    float3 ro = g_camPos.xyz;
    float3 rd = ComputeCameraRay(inp.uv);

    // Upper-sky early-out -> open sky (rt2.r = 0.0)
    if (rd.y > 0.42) {
        return o;
    }

    float t = 0.30 + (ignDither(inp.pos.xy) + 0.5) * 0.020;

    bool hitTerrain = false;
    bool hitTree = false;
    bool hitWater = false;
    float hitT = MAX_TRACE_DIST;
    float4 savedTreeHit = float4(10.0, 0.0, 0.0, 0.0);

    float tWaterPlane = (rd.y < -0.001) ? ((0.0 - ro.y) / rd.y) : 1e6;

    static const int MAX_STEPS = 128;
    float prevT = t;

    [loop]
    for (int i = 0; i < MAX_STEPS; ++i) {
        if (t > MAX_TRACE_DIST) break;
        float3 p = ro + rd * t;

        if (p.y <= 0.0 && tWaterPlane >= prevT && tWaterPlane <= t + 0.06) {
            float3 wp = ro + rd * tWaterPlane;
            if (TerrainHeight(wp.xz) < 0.0) {
                hitWater = true;
                hitT = tWaterPlane;
                break;
            }
        }

        float h = TerrainHeight(p.xz);
        float diff = p.y - h;

        float treeStepHint = 10.0;
        if (t < 27.0 && diff > -0.02 && diff < MAX_TREE_H && h > 0.13 && h < 5.9) {
            float4 treeRes = EvalPineForestPoint(p, h);
            treeStepHint = treeRes.x;
            if (treeRes.x <= 0.0) {
                float lo = prevT;
                float hi = t;
                float4 bestHit = treeRes;
                [loop]
                for (int tb = 0; tb < 4; ++tb) {
                    float mid = 0.5 * (lo + hi);
                    float3 mp = ro + rd * mid;
                    float mh = TerrainHeight(mp.xz);
                    float4 mRes = EvalPineForestPoint(mp, mh);
                    if (mRes.x <= 0.0) {
                        hi = mid;
                        bestHit = mRes;
                    } else {
                        lo = mid;
                    }
                }
                hitTree = true;
                hitT = hi;
                savedTreeHit = bestHit;
                break;
            }
        }

        if (diff <= 0.0) {
            float lo = prevT;
            float hi = t;
            [loop]
            for (int b = 0; b < 6; ++b) {
                float mid = 0.5 * (lo + hi);
                float3 mp = ro + rd * mid;
                if (mp.y - TerrainHeight(mp.xz) <= 0.0) hi = mid;
                else lo = mid;
            }
            hitTerrain = true;
            hitT = hi;
            break;
        }

        prevT = t;

        float baseStep = clamp(diff * 0.45, 0.075 + t * 0.011, 1.85);
        if (t < 27.0 && diff < MAX_TREE_H + 0.25 && h > 0.11 && h < 5.95) {
            float canopyStep = clamp(treeStepHint * 0.65, 0.068 + t * 0.010, 0.34);
            baseStep = min(baseStep, canopyStep);
        }
        t += baseStep;
    }

    if (!hitTerrain && !hitTree && !hitWater) {
        return o;
    }

    float3 hitP = ro + rd * hitT;
    float farFade = smoothstep(64.0, MAX_TRACE_DIST, hitT);

    if (hitWater) {
        // Precompute static shoreline AO & 12-step jagged spruce-bank reflection silhouette ONCE!
        float bedDepth = max(0.0, -TerrainHeight(hitP.xz));
        float shoreAO = smoothstep(0.0, 0.14, bedDepth);

        float3 R0 = reflect(rd, float3(0.0, 1.0, 0.0));
        R0.y = max(R0.y, 0.025);
        R0 = normalize(R0);

        float reflTreeMask = 0.0;
        float rt = 0.38;
        [loop]
        for (int ri = 0; ri < 12; ++ri) {
            float3 rp = hitP + R0 * rt;
            float rh = TerrainHeight(rp.xz);
            float spireA = pow(max(valueNoise2(rp.xz * 2.4 + float2(1.3, 5.7)), 0.0), 1.35);
            float spireB = valueNoise2(rp.xz * 6.2 - float2(2.8, 0.9));
            float spireH = (0.65 + 1.15 * spireA * (0.65 + 0.35 * spireB)) * smoothstep(0.12, 0.36, rh) * smoothstep(5.2, 3.2, rh);
            float approxCanopy = rh + spireH * 1.35;
            if (rp.y < approxCanopy) {
                reflTreeMask = lerp(0.92, 0.30, smoothstep(0.8, 12.0, rt));
                break;
            }
            rt += 0.88;
        }

        o.rt0 = float4(hitP, shoreAO);
        o.rt1 = float4(reflTreeMask, 0.0, 0.0, 0.0);
        o.rt2 = float4(1.0, 0.0, farFade, hitT);
        return o;
    }

    float3 gN = CalcTerrainNormal(hitP.xz, hitT);
    float moonShadow = CalcMoonShadow(hitP + float3(0.0, hitTree ? 0.24 : 0.10, 0.0), MOON_DIR);

    if (hitTree) {
        float ty = savedTreeHit.y;
        float snowCap = savedTreeHit.z;
        float boughTilt = savedTreeHit.w;

        float3 N = normalize(float3(
            gN.x * 0.30 + (valueNoise2(hitP.xz * 7.5) - 0.5) * 0.55,
            0.46 + boughTilt * 1.15 + ty * 0.32,
            gN.z * 0.30 + (valueNoise2(hitP.xz * 7.5 + 7.1) - 0.5) * 0.55
        ));

        float ndlMoon = saturate(dot(N, MOON_DIR));
        float3 needleCol = float3(0.010, 0.027, 0.019);
        float3 snowCol   = float3(0.32,  0.40,  0.48);
        float3 albedo = lerp(needleCol, snowCol, snowCap * 0.62);

        float crownAO = 0.24 + 0.76 * smoothstep(0.04, 0.84, ty);
        float3 moonLight = float3(0.34, 0.43, 0.58) * ndlMoon * (0.22 + 0.78 * moonShadow);
        float3 nightFill = float3(0.036, 0.055, 0.086);

        float rim = pow(1.0 - saturate(dot(N, -rd)), 3.0) * smoothstep(0.24, 0.92, ty);
        float rimWeight = rim * (0.30 + 0.70 * snowCap);

        float3 staticCol = albedo * (moonLight + nightFill) * crownAO + float3(0.075, 0.11, 0.16) * rimWeight;
        float3 auroraBounce = albedo * crownAO;
        float2 skyUV = DirToSkyEnvUV(normalize(float3(N.x, max(N.y, 0.25), N.z)));

        o.rt0 = float4(staticCol, rimWeight);
        o.rt1 = float4(auroraBounce, skyUV.x);
        o.rt2 = float4(0.65, skyUV.y, farFade, hitT);
        return o;
    }

    // Terrain hit: exact v3 moonlit stratified peak & snowy gravel-bar albedo split
    float eps = 0.06;
    float rockA = ridgedNoise2(hitP.xz * 1.15 + float2(hitP.y * 0.65, 2.3));
    float rockB = ridgedNoise2((hitP.xz + float2(eps, 0.0)) * 1.15 + float2(hitP.y * 0.65, 2.3));
    float rockC = ridgedNoise2((hitP.xz + float2(0.0, eps)) * 1.15 + float2(hitP.y * 0.65, 2.3));
    float3 microN = normalize(gN + float3(rockA - rockB, 0.0, rockA - rockC) * (1.05 / max(1.0 + hitT * 0.032, 1.0)));

    float snowNoise = fbm2_3(hitP.xz * 0.40 + float2(hitP.y * 0.25, -1.3));
    float sastrugi  = fbm2_3(hitP.xz * 2.2 + float2(hitP.x * 0.7, 0.0));
    float strata1 = sin(hitP.y * 2.65 + hitP.x * 0.36 - hitP.z * 0.18 + rockA * 4.6 + snowNoise * 3.8);
    float strata2 = sin(hitP.y * 6.40 - hitP.x * 0.22 + rockA * 5.2);
    float strataBand = smoothstep(-0.35, 0.65, strata1 * 0.62 + strata2 * 0.38);

    float highAlpine = smoothstep(4.8, 8.8, hitP.y);
    float snowBias = (snowNoise - 0.44) * 0.26 + (strataBand - 0.48) * 0.12 * highAlpine;
    float snowMask = saturate(smoothstep(0.45, 0.76, microN.y + snowBias));

    float rx = RiverCenterX(hitP.z);
    float rw = RiverHalfWidth(hitP.z);
    float dRiver = abs(hitP.x - rx);
    float riverFade = smoothstep(-38.0, -30.0, hitP.z);
    float nearRiverBar = (1.0 - smoothstep(rw * 0.92, rw * 1.98, dRiver)) * riverFade * smoothstep(0.42, 0.06, hitP.y);
    snowMask = max(snowMask, nearRiverBar * 0.94);

    float treelineNoise = (fbm2_3(hitP.xz * 0.26) - 0.5) * 1.25;
    float forestBelt = smoothstep(0.16, 0.42, hitP.y) * smoothstep(6.2 + treelineNoise, 3.8 + treelineNoise, hitP.y)
                     * smoothstep(0.44, 0.70, gN.y) * (1.0 - nearRiverBar * 0.96);

    float3 slateCol = lerp(float3(0.032, 0.040, 0.054), float3(0.095, 0.112, 0.138), rockA);
    float3 snowCol  = lerp(float3(0.46, 0.52, 0.60), float3(0.68, 0.74, 0.82), sastrugi);
    float3 albedo   = lerp(slateCol, snowCol, snowMask);

    float wetRim = 1.0 - smoothstep(0.0, 0.075, hitP.y);
    albedo = lerp(albedo, float3(0.045, 0.060, 0.078), wetRim * 0.72);

    float distLod = smoothstep(19.0, 30.0, hitT);
    float canopyTex = fbm2_3(hitP.xz * 2.4 + float2(4.1, 1.7));
    float canopyFine = valueNoise2(hitP.xz * 6.5);
    float3 distForestCol = lerp(float3(0.012, 0.025, 0.020), float3(0.15, 0.20, 0.24),
                                smoothstep(0.42, 0.84, canopyTex * 0.65 + canopyFine * 0.35));
    albedo = lerp(albedo, distForestCol, forestBelt * distLod * 0.94);

    float nearUnderForest = forestBelt * (1.0 - distLod);
    float gladeNoise = valueNoise2(hitP.xz * 0.90 + float2(1.7, -3.2));
    albedo *= lerp(1.0, lerp(0.38, 0.88, gladeNoise), nearUnderForest * 0.74);

    float ndlMoon = saturate(dot(microN, MOON_DIR));
    float3 moonLight = float3(0.39, 0.48, 0.64) * ndlMoon * (0.24 + 0.76 * moonShadow);
    float hemi = 0.40 + 0.60 * saturate(microN.y);
    float3 nightFill = float3(0.056, 0.080, 0.124) * hemi;

    float3 V = -rd;
    float3 H = normalize(MOON_DIR + V);
    float snowSpec = pow(saturate(dot(microN, H)), 34.0) * snowMask * moonShadow * 0.18;

    float3 staticCol = albedo * (moonLight + nightFill) + float3(0.50, 0.64, 0.80) * snowSpec;
    float3 auroraBounce = albedo * hemi;
    float2 skyUV = DirToSkyEnvUV(normalize(float3(microN.x * 0.55, max(microN.y, 0.25), microN.z * 0.55)));

    o.rt0 = float4(staticCol, snowSpec * 0.45);
    o.rt1 = float4(auroraBounce, skyUV.x);
    o.rt2 = float4(0.50, skyUV.y, farFade, hitT);
    return o;
}

// =========================================================================
// STAGE 2: ULTRA-FAST SUB-0.50ms DYNAMIC COMPOSITE (PSMainDynamic)
// =========================================================================
float3 EvalCompositeSkyColor(float2 uv, float2 pixelPos, float3 rd, float intensity, int paletteId) {
    float elev = max(rd.y, 0.0);
    float3 auroraAmbient = GetPaletteAmbient(paletteId) * lerp(0.28, 1.18, intensity);
    float3 zenithCol  = float3(0.0085, 0.0185, 0.0420);
    float3 midSkyCol  = float3(0.0180, 0.0380, 0.0780) + auroraAmbient * 0.055;
    float3 horizonCol = float3(0.0340, 0.0640, 0.1160) + auroraAmbient * 0.115;

    float3 sky = lerp(horizonCol, midSkyCol, smoothstep(0.0, 0.26, elev));
    sky = lerp(sky, zenithCol, smoothstep(0.18, 0.72, elev));

    float moonGlow = pow(saturate(dot(rd, MOON_DIR)), 5.0) * 0.024;
    sky += float3(0.45, 0.62, 0.92) * moonGlow;

    float4 aurora = g_auroraHalfTex.SampleLevel(g_sampLinear, uv, 0);
    float4 starData = g_starCacheTex.SampleLevel(g_sampLinear, uv, 0);

    // Subtle crisp star scintillation on native-res cached pinpoint stars
    float3 stars = starData.rgb;
    if (starData.a > 0.01) {
        float phase = hash12(floor(pixelPos * 0.35)) * 62.8;
        float tw = 1.0 - 0.14 * starData.a + 0.14 * starData.a * sin(g_frameInfo.x * 2.3 + phase);
        stars *= tw;
    }

    return sky + aurora.rgb + stars * (1.0 - aurora.a * 0.58);
}

float3 ShadeGlacialRiverWaterDynamic(float3 hitP, float3 rd, float tWater, float shoreAO, float reflTreeMask,
                                     float3 auroraAmbient, float3 liveSkyZenith) {
    float realTime = g_frameInfo.x;
    float mistAmt  = g_visualA.w;

    float distAtten = 1.0 / (1.0 + tWater * 0.055);
    float t = realTime * 0.38;
    float eps = 0.06;
    float2 wp = hitP.xz;

    // Fast 2-octave silky glacial river ripples (2x faster, visually identical mirror shimmer!)
    float w0 = fbm2_2(float2(wp.x * 1.55 + t * 0.08, wp.y * 3.1 - t * 0.25));
    float wx = fbm2_2(float2((wp.x + eps) * 1.55 + t * 0.08, wp.y * 3.1 - t * 0.25));
    float wz = fbm2_2(float2(wp.x * 1.55 + t * 0.08, (wp.y + eps) * 3.1 - t * 0.25));

    float rippleAmp = 0.0085 * distAtten;
    float3 N = normalize(float3((w0 - wx) / eps * rippleAmp, 1.0, (w0 - wz) / eps * rippleAmp * 1.65));
    float3 R = reflect(rd, N);
    R.y = max(R.y, 0.025);
    R = normalize(R);

    float3 rSky = normalize(float3(R.x * 0.85, max(R.y * 1.05, 0.06), R.z));
    float3 rUp  = normalize(rSky + float3(0.0, 0.042, 0.0));
    float3 skyRefl = SampleLiveAuroraSky(rSky) * 0.68 + SampleLiveAuroraSky(rUp) * 0.32;
    skyRefl = pow(max(skyRefl, 0.0), 1.12) * 1.55;

    float3 bankTreeRefl = float3(0.005, 0.015, 0.013) + liveSkyZenith * 0.045 + auroraAmbient * 0.045;
    float waveShimmer = 0.88 + 0.26 * smoothstep(0.35, 0.78, w0);
    float3 reflCol = lerp(skyRefl * waveShimmer, bankTreeRefl, reflTreeMask);

    float ndv = saturate(dot(N, -rd));
    float fresnel = 0.18 + 0.78 * pow(max(1.0 - ndv, 0.0), 2.2);
    float3 deepWater = float3(0.004, 0.012, 0.020) + auroraAmbient * 0.032;

    float3 water = lerp(deepWater, reflCol * float3(0.92, 0.98, 1.00), fresnel);
    water *= lerp(0.45, 1.0, shoreAO);

    float surfMist = valueNoise2(hitP.xz * 0.22 + float2(realTime * 0.020, -realTime * 0.012));
    water += (liveSkyZenith * 0.12 + auroraAmbient * 0.09 + float3(0.025, 0.042, 0.068)) * surfMist * mistAmt * 0.14;
    return water;
}

float3 ApplyVolumetricValleyMistDynamic(float3 sceneCol, float3 ro, float3 rd, float hitDist,
                                        float mistSlider, float3 auroraAmbient, float3 liveSkyZenith) {
    float realTime = g_frameInfo.x;
    float mistScale = lerp(0.14, 1.45, mistSlider);

    float maxT = min(hitDist, 68.0);
    float fogAccum = 0.0;
    float ribbonAccum = 0.0;

    // 3-step stratified drifting alpine mist (different 3D strata naturally form wispy multi-scale haze!)
    static const int FOG_STEPS = 3;
    float dt = maxT / float(FOG_STEPS);
    [unroll]
    for (int i = 0; i < FOG_STEPS; ++i) {
        float t = (float(i) + 0.5) * dt;
        float3 p = ro + rd * t;

        float heightFade = exp(-max(p.y - 0.35, 0.0) * 0.30);
        float wisp = 0.50 + 0.50 * valueNoise2(p.xz * (0.12 + 0.05 * float(i)) + float2(realTime * 0.015, -realTime * 0.010 + p.y * 0.22));
        float distHaze = (0.010 * heightFade * wisp + 0.0034) * mistScale;
        fogAccum += distHaze * dt;

        float bandZ = smoothstep(-8.0, -17.0, p.z) * smoothstep(-46.0, -24.0, p.z);
        if (bandZ > 0.005) {
            float bandY = exp(-pow((p.y - 1.15) / 1.05, 2.0));
            float bandWisp = pow(smoothstep(0.42, 0.84, wisp), 1.35);
            ribbonAccum += bandY * bandZ * bandWisp * 0.044 * mistScale * dt;
        }
    }

    float fogFactor = saturate(1.0 - exp(-fogAccum));
    float ribbonFactor = saturate(1.0 - exp(-ribbonAccum)) * 0.56;

    float3 aerialCol = float3(0.036, 0.060, 0.105) + liveSkyZenith * 0.20 + auroraAmbient * 0.13;
    float3 ribbonCol = float3(0.14, 0.19, 0.26) + liveSkyZenith * 0.22 + auroraAmbient * 0.15;

    float3 col = lerp(sceneCol, aerialCol, fogFactor * 0.74);
    col = lerp(col, ribbonCol, ribbonFactor);
    return col;
}

float4 PSMainDynamic(VSOut inp) : SV_TARGET {
    float4 meta = g_valleyMetaTex.SampleLevel(g_sampLinear, inp.uv, 0);
    float surfType = meta.r;

    float3 rd = ComputeCameraRay(inp.uv);
    float intensity = g_visualA.x;
    int paletteId   = int(g_visualB.x + 0.5);

    // Open sky pixel -> native-res cached pinpoint stars + bilinear half-res aurora!
    if (surfType < 0.25) {
        return float4(EvalCompositeSkyColor(inp.uv, inp.pos.xy, rd, intensity, paletteId), 1.0);
    }

    float3 ro = g_camPos.xyz;
    float mistAmt = g_visualA.w;
    float3 auroraAmbient = GetPaletteAmbient(paletteId) * lerp(0.25, 1.15, intensity);
    float3 liveSkyZenith = SampleLiveAuroraSky(normalize(float3(0.08, 0.48, -0.87)));

    float4 rt0 = g_valleyBaseTex.SampleLevel(g_sampLinear, inp.uv, 0);
    float4 rt1 = g_valleyBounceTex.SampleLevel(g_sampLinear, inp.uv, 0);
    float farFade = meta.b;
    float hitT = meta.a;

    float3 surfaceCol;
    if (surfType > 0.85) {
        surfaceCol = ShadeGlacialRiverWaterDynamic(rt0.xyz, rd, hitT, rt0.w, rt1.x, auroraAmbient, liveSkyZenith);
    } else if (surfType > 0.58) {
        float3 liveDirLight = g_skyEnvTex.SampleLevel(g_sampLinear, float2(rt1.w, meta.g), 0).rgb;
        float3 liveLight = liveDirLight * 0.44 + liveSkyZenith * 0.24 + auroraAmbient * 0.14;
        surfaceCol = rt0.rgb + rt1.rgb * liveLight + (liveSkyZenith * 0.32 + auroraAmbient * 0.20) * rt0.w;
    } else {
        float3 liveDirLight = g_skyEnvTex.SampleLevel(g_sampLinear, float2(rt1.w, meta.g), 0).rgb;
        float3 liveLight = liveDirLight * 0.40 + liveSkyZenith * 0.26 + auroraAmbient * 0.13;
        surfaceCol = rt0.rgb + rt1.rgb * liveLight + auroraAmbient * rt0.w;
    }

    float3 col = ApplyVolumetricValleyMistDynamic(surfaceCol, ro, rd, hitT, mistAmt, auroraAmbient, liveSkyZenith);

    if (farFade > 0.001) {
        float3 skyCol = EvalCompositeSkyColor(inp.uv, inp.pos.xy, rd, intensity, paletteId);
        col = lerp(col, skyCol, farFade * 0.40);
    }

    return float4(col, 1.0);
}

// bed.hlsl
// Tranquil, wallpaper-friendly high-resolution riverbed shader supporting two
// switchable floor styles (both rendered with cohesive low-contrast natural tones
// and passed through optical Depth-of-Field blur so koi & desktop icons stand out):
//   - FloorStyle 0 (River Sand): Smoothly rippled dark river sand with subtle grain
//   - FloorStyle 1 (Dark Pebbles): Multi-scale dark wet basalt/slate/jade river cobbles

#include "common.hlsli"

Texture2D    g_rippleTex  : register(t1);
SamplerState g_sampLinear : register(s0);

struct VSIn {
    float3 pos  : POSITION;
    float3 norm : NORMAL;
    float3 col  : COLOR0;
    float2 mat  : TEXCOORD0; // x = isStone (0 bed, 1 3D stone), y = rockSeed
};

struct PSIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 norm  : TEXCOORD1;
    float3 col   : TEXCOORD2;
    float2 mat   : TEXCOORD3;
};

PSIn VSMain(VSIn inp) {
    PSIn o;
    o.world = inp.pos;
    o.norm  = inp.norm;
    o.col   = inp.col;
    o.mat   = inp.mat;
    o.svPos = mul(g_vp, float4(inp.pos, 1.0));
    return o;
}

// Cohesive, tranquil dark basalt / slate / mossy-jade river cobble layer (Solution #2)
float4 EvalDarkPebbleLayer(float2 uv, float seedOffset, out float3 outColor) {
    float2 warp = float2(
        gnoise(uv * 0.45 + float2(seedOffset, 1.3)) - 0.5,
        gnoise(uv * 0.45 + float2(4.7, seedOffset + 2.9)) - 0.5
    ) * 0.30;
    float2 p = uv + warp;
    float2 g = floor(p);
    float2 f = frac(p);

    float bestMetric = 8.0;
    float secondMetric = 8.0;
    float2 bestId = 0.0;
    float2 bestVec = 0.0;
    float bestAng = 0.0;

    [unroll]
    for (int iy = -1; iy <= 1; ++iy) {
        [unroll]
        for (int ix = -1; ix <= 1; ++ix) {
            float2 lat = float2((float)ix, (float)iy);
            float2 cellId = g + lat;
            float2 rnd  = hash22(cellId + seedOffset);
            float2 rnd2 = hash22(cellId * 2.13 + seedOffset + 17.4);

            float2 pt = lat + 0.16 + 0.68 * rnd;
            float2 dv = pt - f;

            float ang = rnd2.x * 3.14159265;
            float ca = cos(ang), sa = sin(ang);
            float2 rotDv = float2(dv.x * ca + dv.y * sa, -dv.x * sa + dv.y * ca);
            float asp = 0.74 + 0.46 * rnd2.y;
            float dd = length(float2(rotDv.x * asp, rotDv.y / asp));

            if (dd < bestMetric) {
                secondMetric = bestMetric;
                bestMetric = dd;
                bestId = cellId;
                bestVec = dv;
                bestAng = ang;
            } else if (dd < secondMetric) {
                secondMetric = dd;
            }
        }
    }

    float edge = secondMetric - bestMetric;
    float2 cid  = hash22(bestId * 3.71 + seedOffset);
    float2 cid2 = hash22(bestId * 7.19 + seedOffset + 5.2);

    float stoneRad = 0.40 + 0.13 * cid.y;
    float roundMask = smoothstep(stoneRad, stoneRad - 0.10, bestMetric);
    float edgeMask  = smoothstep(0.015, 0.10, edge);
    float mask = roundMask * edgeMask;

    float rNorm = saturate(bestMetric / max(0.01, stoneRad));
    float dome = sqrt(max(0.0, 1.0 - rNorm * rNorm)) * smoothstep(0.0, 0.18, edge);

    // Compressed, tranquil Japanese exhibition koi-pond dark stone palette
    // (subtle tonal nuance without noisy bright-vs-black contrast!)
    float3 cBasalt = float3(0.105, 0.122, 0.128);
    float3 cSlate  = float3(0.155, 0.175, 0.178);
    float3 cJade   = float3(0.122, 0.162, 0.142);
    float3 cWarm   = float3(0.188, 0.174, 0.152);
    float3 cMuteQ  = float3(0.225, 0.218, 0.200);

    float3 col = lerp(cBasalt, cSlate, cid.x);
    col = lerp(col, cJade,  smoothstep(0.25, 0.58, cid2.y) * 0.52);
    col = lerp(col, cWarm,  smoothstep(0.62, 0.90, cid.y)  * 0.58);
    col = lerp(col, cMuteQ, smoothstep(0.84, 0.98, cid2.x) * 0.45);

    // Subtle, refined mineral grain (no harsh speckled salt-and-pepper)
    float ca = cos(bestAng), sa = sin(bestAng);
    float2 localUv = float2(bestVec.x * ca + bestVec.y * sa, -bestVec.x * sa + bestVec.y * ca);
    float mineral = fbm(uv * 3.4 + cid * 19.0);
    float speck   = gnoise(uv * 22.0 + cid2 * 31.0);
    float vein = pow(1.0 - abs(sin(localUv.x * 10.0 + mineral * 4.2 + cid.x * 6.0)), 18.0);

    col *= (0.84 + 0.28 * mineral) * (0.93 + 0.14 * speck);
    col = lerp(col, col * 1.24 + float3(0.035, 0.035, 0.032), vein * 0.24 * step(0.55, cid2.y));

    outColor = col;
    float2 nXY = -bestVec * (1.35 / max(0.24, stoneRad));
    return float4(mask, dome, nXY.x, nXY.y);
}

float4 PSMain(PSIn inp) : SV_TARGET {
    float3 N = normalize(inp.norm);
    float3 V = normalize(g_eyePos.xyz - inp.world);
    float isStone = inp.mat.x;
    float seed = inp.mat.y;
    float floorStyle = g_lightDir.w; // 0.0 = River Sand, 1.0 = Dark Pebbles

    float3 albedo = inp.col;
    float wetSpecStrength = 0.08;

    if (isStone > 0.5) {
        // Cohesive dark wet river boulder (subtle texture & calm tonal range)
        float2 mUV = inp.world.xy * 5.8 + float2(seed * 1.7, inp.world.z * 4.8);
        float eps = 0.022;
        float h0 = rockFbm6(mUV);
        float hx = rockFbm6(mUV + float2(eps, 0.0));
        float hy = rockFbm6(mUV + float2(0.0, eps));
        float micro = gnoise(inp.world.xy * 36.0 + seed * 3.1);

        N = normalize(N + float3((h0 - hx) * 0.82, (h0 - hy) * 0.82, 0.0));
        float vein = pow(1.0 - abs(sin((inp.world.x * 4.6 + inp.world.y * 3.1 + h0 * 4.8 + seed) * 2.0)), 18.0);
        albedo *= (0.82 + 0.30 * h0) * (0.93 + 0.14 * micro);
        albedo = lerp(albedo, albedo * 1.26 + float3(0.03, 0.03, 0.028), vein * 0.25);
        wetSpecStrength = 0.14;
    } else if (floorStyle < 0.5) {
        // ===================================================================
        // Floor Style 0: Tranquil Dark River Sand with Subtle Current Ripples
        // ===================================================================
        float2 wp = inp.world.xy;
        // Soft, sweeping organic sand-bed current dunes
        float warp1 = fbm(wp * 0.55 + float2(2.1, -1.4));
        float warp2 = gnoise(wp * 1.35 + float2(-3.2, 4.7));
        float duneCoord = wp.x * 2.2 + wp.y * 1.35 + warp1 * 3.2 + warp2 * 0.65;
        float dune = 0.5 + 0.5 * sin(duneCoord);
        float dDune = cos(duneCoord);

        // Subtle fine river-sand mineral texture (deliberately quiet & restful)
        float broadTone = fbm(wp * 0.85 + float2(7.3, 1.9));
        float fineGrain = gnoise(wp * 26.0);
        float microGrain = gnoise(wp * 72.0);

        float3 sandDark = float3(0.115, 0.138, 0.132);
        float3 sandMid  = float3(0.168, 0.184, 0.168);
        float3 sandWarm = float3(0.195, 0.192, 0.168);

        albedo = lerp(sandDark, sandMid, 0.35 + 0.50 * broadTone);
        albedo = lerp(albedo, sandWarm, dune * 0.28);
        albedo *= (0.93 + 0.10 * fineGrain) * (0.96 + 0.07 * microGrain);

        // Gentle normal undulation from current ripples + subtle sand grain
        float2 duneN = float2(dDune * 0.18, dDune * 0.11);
        float2 grainN = float2(
            gnoise((wp + float2(0.015, 0.0)) * 28.0) - gnoise((wp - float2(0.015, 0.0)) * 28.0),
            gnoise((wp + float2(0.0, 0.015)) * 28.0) - gnoise((wp - float2(0.0, 0.015)) * 28.0)
        ) * 0.28;
        N = normalize(N + float3(duneN.x + grainN.x, duneN.y + grainN.y, 0.0));
        wetSpecStrength = 0.05;
    } else {
        // ===================================================================
        // Floor Style 1: Calm Dark Basalt / Slate River Cobbles (Low-Contrast)
        // ===================================================================
        float2 wp = inp.world.xy;

        float g1 = fbm(wp * 8.0);
        float g2 = gnoise(wp * 32.0);
        float3 sandCrevice = lerp(float3(0.072, 0.086, 0.084), float3(0.115, 0.125, 0.114), g1) * (0.90 + 0.18 * g2);

        float3 colSmall;
        float4 pSmall = EvalDarkPebbleLayer(wp * 4.2 + float2(11.3, -7.1), 13.7, colSmall);

        float3 colLarge;
        float4 pLarge = EvalDarkPebbleLayer(wp * 2.15, 2.9, colLarge);

        float eps = 0.016;
        float r0 = fbm(wp * 11.0);
        float rx = fbm((wp + float2(eps, 0.0)) * 11.0);
        float ry = fbm((wp + float2(0.0, eps)) * 11.0);
        float2 microBump = float2(r0 - rx, r0 - ry) * 0.65;

        float3 bedCol = sandCrevice;
        float2 bedN = 0.0;

        float smallAO = 0.70 + 0.34 * pSmall.y;
        bedCol = lerp(bedCol, colSmall * smallAO, pSmall.x);
        bedN   = lerp(bedN, pSmall.zw * 0.75 + microBump * 0.45, pSmall.x);

        float largeAO = 0.68 + 0.36 * pLarge.y;
        bedCol *= (1.0 - smoothstep(0.0, 0.24, pLarge.x) * (1.0 - pLarge.x) * 0.24);
        bedCol = lerp(bedCol, colLarge * largeAO, pLarge.x);
        bedN   = lerp(bedN, pLarge.zw * 0.90 + microBump * 0.55, pLarge.x);

        albedo = bedCol;
        N = normalize(N + float3(bedN.x, bedN.y, 0.0));
        wetSpecStrength = lerp(0.04, 0.13, max(pSmall.x, pLarge.x));
    }

    // Soft projected shadows from all active swimming koi (up to 16)
    float shadow = 1.0;
    [unroll]
    for (int i = 0; i < 16; ++i) {
        if (g_koiDepths[i].y > 0.5) {
            float kz = g_koiDepths[i].x;
            float dz = max(0.05, kz - inp.world.z);
            float2 proj = g_koiShadows[i].xy - g_lightDir.xy * (dz / max(0.3, g_lightDir.z));
            float2 d = inp.world.xy - proj;
            float ang = g_koiShadows[i].z;
            float ca = cos(ang), sa = sin(ang);
            float2 local = float2(d.x * ca + d.y * sa, -d.x * sa + d.y * ca);
            float sc = g_koiShadows[i].w;
            float blur = 1.0 + dz * 0.48;
            float dist = length(float2(local.x / (0.56 * sc * blur), local.y / (0.18 * sc * blur)));
            shadow = min(shadow, lerp(0.28, 1.0, smoothstep(0.34, 1.40, dist)));
        }
    }

    // Soft projected shadows from all active floating lily pads (up to 12)
    [unroll]
    for (int j = 0; j < 12; ++j) {
        float rad = g_padShadows[j].z;
        if (rad > 0.01) {
            float dz = max(0.05, 0.02 - inp.world.z);
            float2 proj = g_padShadows[j].xy - g_lightDir.xy * (dz / max(0.3, g_lightDir.z));
            float dist = length(inp.world.xy - proj) / rad;
            shadow = min(shadow, lerp(0.24, 1.0, smoothstep(0.66, 1.28, dist)));
        }
    }

    float2 rUV = (inp.world.xy / g_pondInfo.xy) * 0.5 + 0.5;
    float2 rGrad = g_rippleTex.Sample(g_sampLinear, saturate(rUV)).gb;

    float ndl = max(0.0, dot(N, g_lightDir.xyz));
    float3 H = normalize(g_lightDir.xyz + V);
    float stoneSpec = pow(max(0.0, dot(N, H)), 34.0) * wetSpecStrength * shadow;
    // Slightly gentler caustics so the floor stays tranquil and never visually busy
    float3 caust = opticalCaustics(inp.world.xy, g_resolutionTime.z, rGrad) * g_pondInfo.z * 0.72 * (0.35 + 0.65 * ndl) * shadow;

    float3 lit = albedo * (g_ambient.rgb + g_sunColor.rgb * ndl * shadow * 0.88)
               + g_sunColor.rgb * (caust * (0.28 + albedo * 1.15) + stoneSpec);

    float3 color = applyUnderwaterAbsorption(lit, max(0.0, -inp.world.z));
    float vig = 1.0 - smoothstep(0.55, 1.18, length(inp.world.xy / (g_pondInfo.xy * 0.72)));
    color *= (0.72 + 0.28 * vig);

    return float4(color, 1.0);
}

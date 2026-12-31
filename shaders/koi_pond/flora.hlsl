// flora.hlsl
// Above-water 3D objects:
//   - VSLilyPad / PSLilyPad: Dichotomously veined, mottled lily pads with lotus
//     contact AO and 3D-shaded hydrophobic water beads.
//   - VSProp / PSProp: 4-whorl 3D sacred lotus blossoms with cavity AO & SSS,
//     drifting sakura/maple petals, food pellets, and falling/sinking splash stones.

#include "common.hlsli"

// ===========================================================================
// 1. 3D Lily Pads
// ===========================================================================
struct VSPadIn {
    float3 pos  : POSITION;
    float3 norm : NORMAL;
    float2 uv   : TEXCOORD0;
};

struct PSPadIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 norm  : TEXCOORD1;
    float2 uv    : TEXCOORD2;
};

PSPadIn VSLilyPad(VSPadIn inp) {
    float rot = g_objMotion.x;
    float radius = g_objPosScale.w;
    float2 tilt = g_objExtra.zw;

    float c = cos(rot), s = sin(rot);
    float3 p = float3(inp.pos.x * c - inp.pos.y * s, inp.pos.x * s + inp.pos.y * c, inp.pos.z) * radius;
    p.z += p.x * tilt.x + p.y * tilt.y;
    float3 n = float3(inp.norm.x * c - inp.norm.y * s, inp.norm.x * s + inp.norm.y * c, inp.norm.z);
    n = normalize(float3(n.x - tilt.x, n.y - tilt.y, n.z));

    PSPadIn o;
    o.world = p + g_objPosScale.xyz;
    o.norm  = n;
    o.uv    = inp.uv;
    o.svPos = mul(g_vp, float4(o.world, 1.0));
    return o;
}

float4 PSLilyPad(PSPadIn inp) : SV_TARGET {
    float3 N = normalize(inp.norm);
    float3 V = normalize(g_eyePos.xyz - inp.world);
    float r = length(inp.uv);
    float ang = atan2(inp.uv.y, inp.uv.x);

    float hasLotus = g_objExtra.x;
    float tintShift = g_objExtra.y;
    float2 lotusOffset = g_baseColor.xy;

    float warp = (fbm(inp.uv * 3.2 + tintShift * 5.0) - 0.5) * 0.24;
    float vPrimary = pow(abs(sin((ang + warp) * 7.5)), 24.0) * smoothstep(0.05, 0.20, r);
    float vFork = pow(abs(sin((ang + warp * 1.4) * 15.0 + r * 1.8)), 28.0) * smoothstep(0.32, 0.72, r);
    float vFine = pow(abs(sin((ang - warp) * 30.0)), 32.0) * smoothstep(0.60, 0.94, r);
    float veins = saturate(vPrimary * 0.78 + vFork * 0.48 + vFine * 0.24);

    float micro = fbm(inp.uv * 16.0 + tintShift * 7.0);
    N = normalize(N + float3(cos(ang) * veins * 0.16 + (micro - 0.5) * 0.08,
                             sin(ang) * veins * 0.16 + (micro - 0.5) * 0.08, 0.0));

    float3 centerJade = lerp(float3(0.055, 0.185, 0.072), float3(0.085, 0.220, 0.078), tintShift);
    float3 midLeaf    = lerp(float3(0.115, 0.285, 0.095), float3(0.175, 0.305, 0.105), tintShift);
    float3 bronzeEdge = float3(0.24, 0.145, 0.095);
    float3 veinTone   = float3(0.24, 0.37, 0.14);

    float mottle = fbm(inp.uv * 4.5 + tintShift * 9.0);
    float3 base = lerp(centerJade, midLeaf, smoothstep(0.08, 0.85, r) * 0.75 + mottle * 0.25);
    base = lerp(base, bronzeEdge, smoothstep(0.64, 0.84, mottle) * 0.34 + smoothstep(0.86, 1.02, r) * 0.62);
    base = lerp(base, veinTone, veins * 0.36);
    base *= (0.72 + 0.28 * smoothstep(0.0, 0.16, r));

    float lotusAO = 1.0;
    if (hasLotus > 0.5) {
        lotusAO = lerp(0.42, 1.0, smoothstep(0.14, 0.52, length(inp.uv - lotusOffset)));
    }

    // 3D-shaded hydrophobic water beads on waxy leaf surface
    float2 beadGrid = inp.uv * 6.5;
    float2 cell = floor(beadGrid);
    float2 f = frac(beadGrid) - 0.5;
    float2 rnd = hash22(cell + tintShift * 19.0);
    float hasBead = step(0.86, rnd.x) * step(0.14, r) * step(r, 0.78);
    float2 bd = f - (rnd - 0.5) * 0.45;
    float bRad = 0.075 + 0.055 * rnd.y;
    float bDist = length(bd) / bRad;
    float inBead = hasBead * (1.0 - smoothstep(0.88, 1.04, bDist));
    float beadShadow = hasBead * (1.0 - smoothstep(0.75, 1.35, length(bd + g_lightDir.xy * 0.04) / bRad)) * (1.0 - inBead);
    float3 beadN = normalize(float3(bd / bRad * 0.85, sqrt(max(0.05, 1.0 - min(0.95, bDist * bDist)))));
    float3 effN = normalize(lerp(N, beadN, inBead));

    float ndl = max(0.0, dot(effN, g_lightDir.xyz));
    float3 H = normalize(g_lightDir.xyz + V);
    float waxySpec = pow(max(0.0, dot(N, H)), 34.0) * 0.16;
    float beadSpec = pow(max(0.0, dot(beadN, H)), 120.0) * 1.45 * inBead;
    float beadCaustic = max(0.0, dot(-beadN.xy, g_lightDir.xy)) * 0.25 * inBead;
    float leafSSS = pow(max(0.0, dot(-V, g_lightDir.xyz)), 2.0) * 0.12;

    float3 col = base * (1.0 - beadShadow * 0.42) * lotusAO
               * (g_ambient.rgb * 1.05 + g_sunColor.rgb * (0.20 + 0.78 * ndl + leafSSS))
               + g_sunColor.rgb * (waxySpec * (1.0 - inBead) + beadSpec + beadCaustic);

    float2 screenUV = inp.svPos.xy / g_resolutionTime.xy;
    float frameVig = 1.0 - 0.15 * dot(screenUV - 0.5, screenUV - 0.5);
    col = acesFilm(col * frameVig);
    col = saturate(col + ignDither(inp.svPos.xy) / 255.0);
    return float4(col, 1.0);
}

// ===========================================================================
// 2. 3D Lotus Blossoms, Floating Petals, Food Pellets, and Dropped Pebbles
// ===========================================================================
struct VSPropIn {
    float3 pos  : POSITION;
    float3 norm : NORMAL;
    float3 col  : COLOR0;
    float4 meta : TEXCOORD0; // x = petalT, y = petalV, z = ao, w = isStamen/solid
};

struct PSPropIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 norm  : TEXCOORD1;
    float3 col   : TEXCOORD2;
    float4 meta  : TEXCOORD3;
};

PSPropIn VSProp(VSPropIn inp) {
    float rot = g_objMotion.x;
    float sc  = g_objPosScale.w;
    float c = cos(rot), s = sin(rot);
    float3 p = float3(inp.pos.x * c - inp.pos.y * s, inp.pos.x * s + inp.pos.y * c, inp.pos.z) * sc;
    float3 n = float3(inp.norm.x * c - inp.norm.y * s, inp.norm.x * s + inp.norm.y * c, inp.norm.z);

    PSPropIn o;
    o.world = p + g_objPosScale.xyz;
    o.norm  = normalize(n);
    o.col   = inp.col;
    o.meta  = inp.meta;
    o.svPos = mul(g_vp, float4(o.world, 1.0));
    return o;
}

float4 PSProp(PSPropIn inp, bool isFrontFace : SV_IsFrontFace) : SV_TARGET {
    float3 N = normalize(inp.norm);
    if (!isFrontFace) N = -N;
    float3 V = normalize(g_eyePos.xyz - inp.world);

    float pt = inp.meta.x;
    float pv = inp.meta.y;
    float ao = inp.meta.z;
    float isSolid = inp.meta.w;

    float3 albedo = inp.col * g_baseColor.rgb;
    if (isSolid < 0.5) {
        float stria = 0.94 + 0.08 * sin(pv * 36.0 + sin(pt * 6.0) * 0.6);
        float centerKeel = 1.0 - 0.06 * exp(-pv * pv * 18.0);
        albedo *= stria * centerKeel;
    }

    float ndl = max(0.0, dot(N, g_lightDir.xyz));
    float wrap = max(0.0, (dot(N, g_lightDir.xyz) + 0.55) / 1.55);
    float thickness = (isSolid < 0.5) ? (0.35 + 0.65 * pt) : 0.12;
    float3 sssCol = albedo * float3(1.12, 0.88, 0.92) * thickness * 0.34;
    float3 H = normalize(g_lightDir.xyz + V);
    float spec = pow(max(0.0, dot(N, H)), 28.0) * 0.16;

    float3 col = albedo * ao * (g_ambient.rgb * 1.15 + g_sunColor.rgb * (0.18 + 0.72 * wrap + 0.22 * ndl))
               + g_sunColor.rgb * (sssCol * ao + spec * ao);

    float2 screenUV = inp.svPos.xy / g_resolutionTime.xy;
    float frameVig = 1.0 - 0.15 * dot(screenUV - 0.5, screenUV - 0.5);
    col = acesFilm(col * frameVig);
    col = saturate(col + ignDither(inp.svPos.xy) / 255.0);
    return float4(col, g_baseColor.a);
}

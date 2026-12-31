// koi.hlsl
// Articulated 3D Nishikigoi koi shader: vertex spine S-wave deformation + turn
// C-curve + pectoral fin sculling, scalloped scale micro-bump, operculum gill
// crease, bold dorsal saddle markings, multi-layered iris eyes, and rayed fins.

#include "common.hlsli"

struct VSIn {
    float3 pos  : POSITION;
    float3 norm : NORMAL;
    float4 meta : TEXCOORD0; // x = spineS, y = radialU/irisDot, z = partId, w = finFrac
};

struct PSIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 norm  : TEXCOORD1;
    float4 meta  : TEXCOORD2;
    float3 local : TEXCOORD3;
};

PSIn VSMain(VSIn inp) {
    float s = inp.meta.x;
    float partId = inp.meta.z;
    float finFrac = inp.meta.w;

    float3 p = inp.pos;
    float3 n = inp.norm;

    float heading   = g_objMotion.x;
    float swimPhase = g_objMotion.y;
    float turnBend  = g_objMotion.z;
    float pitch     = g_objMotion.w;

    float waveAmp = 0.014 + 0.165 * pow(clamp(s, 0.0, 1.05), 1.65);
    float waveArg = swimPhase - s * 5.6;
    float sway = sin(waveArg) * waveAmp;
    float dSway = -5.6 * cos(waveArg) * waveAmp;
    float curve = turnBend * pow(clamp(s, 0.0, 1.05), 1.5) * 0.34;

    if (partId > 1.5 && partId < 3.5) {
        float side = (partId < 2.5) ? 1.0 : -1.0;
        p.x += sin(swimPhase * 0.65 + side * 0.9 - finFrac * 1.4) * 0.055 * finFrac;
        p.z += cos(swimPhase * 0.65 + side * 0.9) * 0.024 * finFrac;
    }
    if (partId > 0.5 && partId < 1.5) {
        sway += sin(swimPhase - 6.8 - finFrac * 2.2) * 0.054 * finFrac;
    }
    if (partId > 3.5 && partId < 4.5) {
        sway += sin(waveArg - 0.7) * 0.032 * finFrac;
    }

    p.y += sway + curve;
    float slope = clamp((dSway + turnBend * 0.35) * 0.28, -0.55, 0.55);
    n = normalize(float3(n.x - n.y * slope, n.y + n.x * slope, n.z));

    float cp = cos(pitch), sp = sin(pitch);
    float3 pPitch = float3(p.x * cp - p.z * sp, p.y, p.x * sp + p.z * cp);
    float3 nPitch = float3(n.x * cp - n.z * sp, n.y, n.x * sp + n.z * cp);

    float ch = cos(heading), sh = sin(heading);
    float3 wPos = float3(
        pPitch.x * ch - pPitch.y * sh,
        pPitch.x * sh + pPitch.y * ch,
        pPitch.z
    ) * g_objPosScale.w + g_objPosScale.xyz;

    float3 wNorm = normalize(float3(
        nPitch.x * ch - nPitch.y * sh,
        nPitch.x * sh + nPitch.y * ch,
        nPitch.z
    ));

    PSIn o;
    o.world = wPos;
    o.norm  = wNorm;
    o.meta  = inp.meta;
    o.local = inp.pos;
    o.svPos = mul(g_vp, float4(wPos, 1.0));
    return o;
}

float2 koiScalePattern(float2 uv) {
    float2 st = uv * float2(26.0, 34.0);
    float row = floor(st.x);
    st.y += fmod(abs(row), 2.0) * 0.5;
    float2 f = frac(st) - 0.5;
    float d = length(float2(f.x * 1.15 - 0.18, f.y * 1.05));
    float dome = smoothstep(0.56, 0.14, d);
    float rim = smoothstep(0.42, 0.54, d) * (1.0 - smoothstep(0.54, 0.62, d));
    return float2(dome, rim);
}

float4 PSMain(PSIn inp, bool isFrontFace : SV_IsFrontFace) : SV_TARGET {
    float3 N = normalize(inp.norm);
    if (!isFrontFace) N = -N;
    float3 V = normalize(g_eyePos.xyz - inp.world);

    float s = inp.meta.x;
    float u = inp.meta.y;
    float partId = inp.meta.z;
    float finFrac = inp.meta.w;

    float patternType = g_objExtra.x;
    float seed = g_objExtra.y;

    // Multi-layered glossy 3D eyes
    if (partId > 4.5 && partId < 5.5) {
        float irisDot = u;
        float3 pupilCol = float3(0.015, 0.018, 0.025);
        float3 irisRing = float3(0.76, 0.62, 0.28);
        float3 sclera   = float3(0.16, 0.16, 0.17);
        float3 eyeCol = lerp(sclera, irisRing, smoothstep(0.52, 0.66, irisDot));
        eyeCol = lerp(eyeCol, pupilCol, smoothstep(0.74, 0.84, irisDot));
        float3 H = normalize(g_lightDir.xyz + V);
        float catchlight = pow(max(0.0, dot(N, H)), 96.0) * 1.6;
        float3 litEye = eyeCol * (g_ambient.rgb + g_sunColor.rgb * 0.65) + g_sunColor.rgb * catchlight;
        return float4(applyUnderwaterAbsorption(litEye, max(0.0, -inp.world.z)), 1.0);
    }

    // Barbels (whiskers)
    if (partId > 5.5) {
        float3 bCol = g_baseColor.rgb * (g_ambient.rgb + g_sunColor.rgb * 0.72);
        return float4(applyUnderwaterAbsorption(bCol, max(0.0, -inp.world.z)), 0.92);
    }

    float2 scaleCoord = float2(inp.local.x, atan2(inp.local.y, max(0.001, inp.local.z + 0.05)) * 0.18);
    float2 pUV = float2(inp.local.x * 2.6 + seed * 7.3, inp.local.y * 3.6 + seed * 3.1);
    float n1 = fbm(pUV);
    float n2 = fbm(pUV * 1.85 + float2(4.7, -2.3));
    float bellyMask = smoothstep(-0.075, 0.025, inp.local.z);

    float3 col = g_baseColor.rgb;
    float alpha = 1.0;
    float specExp = 48.0;
    float specAmt = 0.55;

    if (partId < 0.5) {
        float bodyMask = smoothstep(0.17, 0.24, s);
        float2 sc = koiScalePattern(scaleCoord);
        float scaleDome = sc.x * bodyMask;
        float scaleRim  = sc.y * bodyMask;

        float gillDist = abs(s - 0.185 - abs(inp.local.y) * 0.18);
        float gillCrease = (1.0 - smoothstep(0.005, 0.022, gillDist)) * smoothstep(0.04, 0.11, abs(inp.local.y));

        N = normalize(N + float3((scaleDome - 0.5) * 0.14 - gillCrease * 0.25, (scaleRim - 0.2) * 0.10, 0.0));

        float edgeMod = (scaleDome - 0.5) * 0.04;
        float warpX = inp.local.x + (n1 - 0.5) * 0.22;
        float warpY = inp.local.y + (n2 - 0.5) * 0.14;
        float saddle1 = 1.0 - smoothstep(0.10, 0.16, length(float2((warpX - 0.24) * 0.85, warpY * 1.15)));
        float saddle2 = 1.0 - smoothstep(0.09, 0.15, length(float2((warpX + 0.02) * 0.90, warpY * 1.10)));
        float saddle3 = 1.0 - smoothstep(0.06, 0.11, length(float2((warpX - 0.39) * 1.25, warpY * 1.45)));
        float hiField = saturate(max(max(saddle1, saddle2), saddle3 * 0.95) + (n1 - 0.48) * 0.65 + edgeMod);

        float sumiSpot1 = 1.0 - smoothstep(0.045, 0.085, length(float2((warpX - 0.12) * 1.2, (warpY - 0.05) * 1.3)));
        float sumiSpot2 = 1.0 - smoothstep(0.040, 0.080, length(float2((warpX + 0.14) * 1.2, (warpY + 0.04) * 1.3)));
        float sumiField = saturate(max(sumiSpot1, sumiSpot2) + (n2 - 0.56) * 0.75 + edgeMod);

        if (patternType < 0.5) {
            float m = smoothstep(0.42, 0.52, hiField) * bellyMask;
            col = lerp(g_baseColor.rgb, g_patchColor.rgb, m);
        } else if (patternType < 1.5) {
            float mRed = smoothstep(0.44, 0.54, hiField) * bellyMask;
            float mBlk = smoothstep(0.50, 0.60, sumiField) * bellyMask;
            col = lerp(g_baseColor.rgb, g_patchColor.rgb, mRed);
            col = lerp(col, g_accentColor.rgb, mBlk);
        } else if (patternType < 2.5) {
            float mRed = smoothstep(0.42, 0.52, hiField);
            float mWht = smoothstep(0.48, 0.58, n2 + edgeMod);
            col = lerp(g_baseColor.rgb, g_patchColor.rgb, mRed);
            col = lerp(col, g_accentColor.rgb, mWht * (1.0 - mRed * 0.68));
        } else if (patternType < 3.5) {
            col = lerp(g_baseColor.rgb, g_patchColor.rgb, smoothstep(0.32, 0.72, n1));
            specExp = 68.0;
            specAmt = 0.85;
        } else if (patternType < 4.5) {
            float crownDist = length(float2((inp.local.x - 0.34) * 1.15, inp.local.y * 1.48));
            float crown = (1.0 - smoothstep(0.058, 0.074, crownDist)) * smoothstep(0.01, 0.05, inp.local.z);
            col = lerp(g_baseColor.rgb, g_patchColor.rgb, crown);
        } else {
            col = lerp(g_baseColor.rgb, g_patchColor.rgb, smoothstep(0.3, 0.7, n1) * 0.32);
            specExp = 72.0;
            specAmt = 0.82;
        }

        col *= (0.93 + 0.11 * scaleDome - 0.13 * scaleRim);
        col *= (1.0 - gillCrease * 0.32);
        col *= (0.86 + 0.18 * smoothstep(-0.08, 0.10, inp.local.z));
    } else {
        float rayFreq = (partId < 1.5) ? 46.0 : 34.0;
        float rays = pow(0.5 + 0.5 * sin(u * rayFreq + finFrac * 3.0), 3.0);
        float leadingBone = smoothstep(0.18, 0.0, u) * (1.0 - finFrac * 0.5);
        col = lerp(g_baseColor.rgb * 0.96, g_finColor.rgb, 0.35 + 0.65 * finFrac);
        col *= (0.88 + 0.18 * rays + 0.12 * leadingBone);
        alpha = clamp(lerp(0.86, 0.20, pow(max(0.0, finFrac), 1.05)) + rays * 0.10 + leadingBone * 0.18, 0.0, 0.95);
        specExp = 24.0;
        specAmt = 0.25;
    }

    float ndl = max(0.0, dot(N, g_lightDir.xyz));
    float wrap = max(0.0, (dot(N, g_lightDir.xyz) + 0.38) / 1.38);
    float3 H = normalize(g_lightDir.xyz + V);
    float spec = pow(max(0.0, dot(N, H)), specExp) * specAmt;
    float rim = pow(saturate(1.0 - max(0.0, dot(N, V))), 3.2) * 0.20;
    float3 caust = opticalCaustics(inp.world.xy, g_resolutionTime.z, 0.0) * g_pondInfo.z * 0.42 * max(0.0, N.z);

    float3 lit = col * (g_ambient.rgb * 1.15 + g_sunColor.rgb * (0.20 + 0.72 * wrap + 0.24 * ndl))
               + g_sunColor.rgb * (spec + caust * 0.85)
               + lerp(g_sunColor.rgb, col, 0.5) * rim;

    float3 finalCol = applyUnderwaterAbsorption(lit, max(0.0, -inp.world.z));
    return float4(finalCol, alpha);
}

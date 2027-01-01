// aurora_sky.hlsl
// Sub-0.50ms split sky & aurora architecture:
//   - PSMainEnv        : 256x128 panoramic sky+aurora envmap (18 steps -> live snow/tree bounce & river refl)
//   - PSMainStarCache  : ONE-TIME full-res native pinpoint 3x3 cube-face starfield + Milky Way cache
//   - PSMainAuroraHalf : Half-res (960x540) 32-step volumetric multi-curtain Aurora Borealis with
//                        2-px ridge-bleed occluded-pixel early-out (zero silhouette upsample halo!)

#include "common.hlsli"

Texture2D    g_valleyMetaTex : register(t0); // Cached valley G-buffer RT2 (R=surfaceType, B=farFade)
SamplerState g_sampLinear    : register(s0);

struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID) {
    VSOut o;
    float2 p = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    o.pos = float4(p, 0.0, 1.0);
    o.uv  = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return o;
}

float3 CubeFaceEqToDir(int face, float2 eq) {
    float2 uv = tan(eq * (PI * 0.25));
    float3 d;
    if (face == 0)      d = float3( 1.0, uv.x, uv.y);
    else if (face == 1) d = float3(-1.0, uv.x, uv.y);
    else if (face == 2) d = float3(uv.x,  1.0, uv.y);
    else if (face == 3) d = float3(uv.x, -1.0, uv.y);
    else if (face == 4) d = float3(uv.x, uv.y,  1.0);
    else                d = float3(uv.x, uv.y, -1.0);
    return normalize(d);
}

float3 EvalStarLayer(float3 rd, float scale, float densityThresh, float brightness,
                     float pixelAng, float elev, out float outStarMask) {
    outStarMask = 0.0;
    float3 a = abs(rd);
    int face;
    float2 faceUV;
    if (a.x >= a.y && a.x >= a.z) {
        face = (rd.x > 0.0) ? 0 : 1;
        faceUV = rd.yz / a.x;
    } else if (a.y >= a.x && a.y >= a.z) {
        face = (rd.y > 0.0) ? 2 : 3;
        faceUV = rd.xz / a.y;
    } else {
        face = (rd.z > 0.0) ? 4 : 5;
        faceUV = rd.xy / a.z;
    }

    float2 eq = atan(faceUV) * (4.0 / PI);
    float2 grid = eq * scale;
    float2 baseCell = floor(grid);

    float3 sum = float3(0.0, 0.0, 0.0);

    [unroll]
    for (int oy = -1; oy <= 1; ++oy) {
        [unroll]
        for (int ox = -1; ox <= 1; ++ox) {
            float2 cell = baseCell + float2(float(ox), float(oy));
            float3 rnd = hash32(cell + float2(float(face) * 41.3, float(face) * 17.9));
            if (rnd.x < densityThresh) continue;

            float2 starEq = (cell + 0.16 + 0.68 * rnd.yz) / scale;
            if (abs(starEq.x) > 1.02 || abs(starEq.y) > 1.02) continue;

            float3 starDir = CubeFaceEqToDir(face, starEq);
            float angDist = length(rd - starDir);
            float pxDist = angDist / max(pixelAng, 1e-5);
            if (pxDist > 4.5) continue;

            float normMag = max((rnd.x - densityThresh) / max(1.0 - densityThresh, 0.001), 0.0);
            float radiusPx = lerp(0.46, 1.06, pow(normMag, 3.2));
            float core = exp(-(pxDist * pxDist) / (radiusPx * radiusPx));
            float halo = exp(-(pxDist * pxDist) / (radiusPx * radiusPx * 5.2)) * 0.13 * smoothstep(0.75, 1.0, normMag);

            float3 starCol;
            if (rnd.z < 0.28)      starCol = float3(0.72, 0.85, 1.00);
            else if (rnd.z < 0.78) starCol = float3(0.95, 0.97, 1.00);
            else                   starCol = float3(1.00, 0.86, 0.68);

            float mag = lerp(0.22, 1.62, pow(normMag, 2.8));
            float w = (core + halo) * mag * brightness;
            sum += starCol * w;
            outStarMask = max(outStarMask, saturate(core * lerp(0.9, 0.35, smoothstep(0.06, 0.52, elev))));
        }
    }
    return sum;
}

float4 EvalStaticStarfield(float3 rd, float starDensity, float pixelAng) {
    if (starDensity <= 0.005) return float4(0.0, 0.0, 0.0, 0.0);
    float elev = max(rd.y, 0.0);
    float horizonFade = smoothstep(0.02, 0.18, elev);

    // Subtle high-altitude arctic Milky Way band
    float3 mwAxis = normalize(float3(-0.38, 0.74, -0.55));
    float mwPlane = abs(dot(rd, mwAxis));
    float mwBand = exp(-mwPlane * mwPlane * 18.0);
    float mwTex = fbm2(rd.xz * 2.8 + float2(rd.y * 1.9, 1.4));
    float3 milkyWay = float3(0.012, 0.020, 0.038) * mwBand * smoothstep(0.38, 0.80, mwTex) * starDensity * horizonFade;

    float d0 = lerp(0.988, 0.930, starDensity);
    float d1 = lerp(0.978, 0.895, starDensity);

    float m0 = 0.0, m1 = 0.0;
    float3 stars = 0.0;
    stars += EvalStarLayer(rd, 24.0, d0, 1.12, pixelAng, elev, m0);
    stars += EvalStarLayer(rd, 54.0, d1, 0.56, pixelAng, elev, m1);

    float3 col = (stars * starDensity + milkyWay) * horizonFade;
    float twinkleMask = saturate(max(m0, m1) * horizonFade);
    return float4(col, twinkleMask);
}

// Gentle single-click sky excitation in 3D angular sky space (az, el)
void EvalSkyExcitations(float az, float elev, out float outBoost, out float outRippleX) {
    outBoost = 0.0;
    outRippleX = 0.0;

    [unroll]
    for (uint i = 0; i < MAX_EXCITES; ++i) {
        float4 ex = g_exciteData[i];
        float strength = ex.w;
        float age = ex.z;
        if (strength > 0.001 && age >= 0.0 && age < 5.5) {
            float dAz = az - ex.x;
            dAz = dAz - TWO_PI * floor((dAz + PI) / TWO_PI);
            float dEl = elev - ex.y;

            float dist = length(float2(dAz * 0.72, dEl * 1.35));
            float env = smoothstep(0.0, 0.42, age) * exp(-max(0.0, age - 0.30) * 0.58) * smoothstep(5.5, 4.0, age) * strength;

            float waveR = 0.05 + age * 0.24;
            float ringW = 0.14 + age * 0.07;
            float ring = exp(-pow((dist - waveR) / ringW, 2.0));
            float core = exp(-pow(dist / (0.28 + age * 0.06), 2.0)) * exp(-age * 0.70);

            outBoost += (ring * 0.72 + core * 0.65) * env;
            outRippleX += sin((dist - waveR) * 14.0) * ring * env * 0.12;
        }
    }
    outBoost = saturate(outBoost);
}

// Volumetric raymarched multi-curtain Aurora Borealis (world forward = -Z)
float3 EvalVolumetricAurora(float3 rd, float2 pixelPos, float simTime,
                            float intensity, int paletteId, int steps, out float outAlpha) {
    outAlpha = 0.0;
    if (intensity <= 0.005 || rd.y < -0.01) return float3(0.0, 0.0, 0.0);

    float elev = max(rd.y, 0.0);
    float az = atan2(rd.x, -rd.z);

    float exciteBoost;
    float exciteRipple;
    EvalSkyExcitations(az, elev, exciteBoost, exciteRipple);

    float t = simTime * 0.36;
    float jitter = ignDither(pixelPos) + 0.5;

    float3 accumCol = float3(0.0, 0.0, 0.0);
    float accumDensity = 0.0;

    float horizonMask = smoothstep(0.010, 0.11, elev);
    float grazingPad = 0.075 * smoothstep(0.26, 0.04, elev);

    // Preserve calm velvety deep-indigo negative space in upper-left desktop icon zone
    float upperLeftCalm = 1.0 - 0.94 * smoothstep(0.04, -0.46, az) * smoothstep(0.16, 0.38, elev);

    float2 skyXZ = float2(rd.x, -rd.z);

    [loop]
    for (int i = 0; i < steps; ++i) {
        float u = (float(i) + jitter) / float(steps);
        float h = lerp(1.10, 3.65, u * u * 0.58 + u * 0.42);

        float denom = max(elev, 0.055) + 0.040 * (1.0 - elev);
        float2 p = skyXZ * (h / denom);

        float pLen = length(p);
        float distFade = exp(-0.042 * pLen);
        if (distFade < 0.015) continue;

        float2 pw = p + float2(exciteRipple * (0.9 + 0.4 * u), 0.0);

        float2 swirl;
        swirl.x = sin(pw.y * 0.52 + t * 0.28) * 0.42 + cos(pw.x * 0.36 - t * 0.20) * 0.28;
        swirl.y = cos(pw.x * 0.46 - t * 0.24) * 0.52 + sin(pw.y * 0.38 + t * 0.17) * 0.26;
        float2 q = pw + swirl * 0.66;

        float2 rayP = p + float2(exciteRipple * 0.45, 0.0) - float2(0.030 * u, 0.020 * u);

        // ---- Curtain 1: Sweeping hero S-ribbon curling out of left-center pass across right massif ----
        float fbm1 = fbm2_3(float2(q.x * 0.25 - t * 0.09, t * 0.06 + 1.3));
        float z1 = 2.45
                 - 0.36 * q.x
                 + 1.05 * sin(q.x * 0.46 + t * 0.22 + 1.15)
                 + 0.44 * cos(q.x * 0.94 - t * 0.31)
                 + (fbm1 - 0.5) * 1.18;
        float d1 = abs(q.y - z1);
        float w1 = lerp(0.054, 0.24, pow(u, 0.88)) + grazingPad;
        float ribbon1 = exp(-(d1 * d1) / (w1 * w1));
        float pleats1 = 0.52 + 0.48 * pow(0.5 + 0.5 * sin(rayP.x * 7.8 + fbm1 * 5.2 - t * 0.65), 1.35);
        float along1 = 0.55 + 0.45 * sin(q.x * 0.62 - t * 0.36 + fbm1 * 3.2);
        ribbon1 *= smoothstep(0.14, 0.84, along1) * (0.48 + 0.72 * pleats1);

        // ---- Curtain 2: Secondary dramatic folded ribbon arching high over center-right ----
        float fbm2v = fbm2_3(float2(q.x * 0.31 + t * 0.10, 4.1 - t * 0.07));
        float z2 = 1.75
                 + 0.24 * q.x
                 - 0.76 * sin(q.x * 0.52 - t * 0.20 + 1.65)
                 + 0.30 * sin(q.x * 1.06 + t * 0.35)
                 + (fbm2v - 0.5) * 1.05;
        float d2 = abs(q.y - z2);
        float w2 = lerp(0.050, 0.22, pow(u, 0.88)) + grazingPad;
        float ribbon2 = exp(-(d2 * d2) / (w2 * w2)) * 0.88;
        float pleats2 = 0.54 + 0.46 * pow(0.5 + 0.5 * cos(rayP.x * 8.6 - fbm2v * 4.8 + t * 0.58), 1.30);
        float along2 = 0.50 + 0.50 * cos(q.x * 0.72 + t * 0.32 - fbm2v * 2.9);
        ribbon2 *= smoothstep(0.16, 0.86, along2) * (0.50 + 0.68 * pleats2);

        // ---- Curtain 3: Distant arctic horizon arc ----
        float z3 = 4.85
                 + 1.25 * sin(q.x * 0.28 + t * 0.15 + 2.1)
                 + 0.48 * cos(q.x * 0.62 - t * 0.22);
        float d3 = abs(q.y - z3);
        float w3 = lerp(0.14, 0.48, u) + grazingPad;
        float ribbon3 = exp(-(d3 * d3) / (w3 * w3)) * 0.54;

        float curtain = max(ribbon1, max(ribbon2 * 0.94, ribbon3));
        curtain += 0.36 * min(ribbon1, ribbon2);

        if (curtain < 0.005) continue;

        // ---- Crisp coherent vertical magnetic field-line pillars ----
        float rayR1 = ridgedNoise2_2(float2(rayP.x * 2.65 + t * 0.15, rayP.y * 0.95 - t * 0.10));
        float rayR2 = ridgedNoise2_2(float2(rayP.x * 6.40 - t * 0.36, rayP.y * 1.75 + t * 0.14));
        float finePillars = pow(saturate(rayR1), 1.55) * (0.50 + 0.82 * rayR2);
        float raySharp = lerp(1.0, 0.46, u);
        float striations = lerp(1.0, 0.18 + 1.52 * finePillars, raySharp);

        float exciteLocal = exciteBoost * (0.25 + 0.75 * smoothstep(0.04, 0.45, curtain));
        striations *= (1.0 + exciteLocal * 0.85);

        float lowerEdge = smoothstep(0.00, 0.075, u);
        float upperDecay = exp(-u * 2.48);
        float lowerRim = exp(-pow((u - 0.088) / 0.055, 2.0)) * 1.05;
        float vertProfile = lowerEdge * upperDecay + lowerRim * smoothstep(0.10, 0.72, curtain);

        float stepDensity = curtain * striations * vertProfile * distFade;
        float3 stepCol = GetAuroraPaletteColor(u, exciteLocal, paletteId);

        float contrib = stepDensity * (1.0 / float(steps)) * 5.05;
        accumCol += stepCol * contrib * (1.0 - saturate(accumDensity * 0.28));
        accumDensity += contrib;
    }

    float intensityScale = lerp(0.12, 1.48, intensity);
    float3 aurora = accumCol * intensityScale * horizonMask * upperLeftCalm;
    aurora = aurora / (1.0 + aurora * 0.22);

    outAlpha = saturate(accumDensity * intensityScale * upperLeftCalm * 0.72);
    return aurora;
}

float3 EvalBaseSkyGradient(float3 rd, float intensity, int paletteId) {
    float elev = max(rd.y, 0.0);
    float3 auroraAmbient = GetPaletteAmbient(paletteId) * lerp(0.28, 1.18, intensity);
    float3 zenithCol  = float3(0.0085, 0.0185, 0.0420);
    float3 midSkyCol  = float3(0.0180, 0.0380, 0.0780) + auroraAmbient * 0.055;
    float3 horizonCol = float3(0.0340, 0.0640, 0.1160) + auroraAmbient * 0.115;

    float3 sky = lerp(horizonCol, midSkyCol, smoothstep(0.0, 0.26, elev));
    sky = lerp(sky, zenithCol, smoothstep(0.18, 0.72, elev));

    float3 moonDir = normalize(float3(-0.56, 0.52, 0.64));
    float moonGlow = pow(saturate(dot(rd, moonDir)), 5.0) * 0.024;
    sky += float3(0.45, 0.62, 0.92) * moonGlow;
    return sky;
}

// Entry 1: 256x128 panoramic hemisphere sky+aurora environment map (18 steps)
float4 PSMainEnv(VSOut inp) : SV_TARGET {
    float3 rd = SkyEnvUVToDir(inp.uv);
    float simTime   = g_resTime.w;
    float intensity = g_visualA.x;
    int paletteId   = int(g_visualB.x + 0.5);

    float3 sky = EvalBaseSkyGradient(rd, intensity, paletteId);
    float auroraAlpha = 0.0;
    float3 aurora = EvalVolumetricAurora(rd, inp.pos.xy, simTime, intensity, paletteId, 18, auroraAlpha);
    return float4(sky + aurora, 1.0);
}

// Entry 2: ONE-TIME full-res static pinpoint starfield + Milky Way cache (baked on Init/Resize/StarDensity)
float4 PSMainStarCache(VSOut inp) : SV_TARGET {
    float3 rd = ComputeCameraRay(inp.uv);
    float pixelAng = max(max(length(ddx(rd)), length(ddy(rd))), 0.00045);

    float4 meta = g_valleyMetaTex.SampleLevel(g_sampLinear, inp.uv, 0);
    if (meta.r > 0.25 && meta.b <= 0.001) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    if (rd.y < -0.05) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    return EvalStaticStarfield(rd, g_visualA.z, pixelAng);
}

// Entry 3: Half-res (960x540) smooth volumetric Aurora Borealis (32 IGN-jittered steps)
// Uses a 4-tap +-2.5px dilation check on g_valleyMetaTex so aurora bleeds cleanly behind
// jagged mountain peaks -> ZERO dark bilinear upsample halo along ridge silhouettes!
float4 PSMainAuroraHalf(VSOut inp) : SV_TARGET {
    float2 invFull = 2.5 / max(g_resTime.xy, float2(1.0, 1.0));
    float4 mU = g_valleyMetaTex.SampleLevel(g_sampLinear, inp.uv + float2(0.0, -invFull.y), 0);
    float4 mD = g_valleyMetaTex.SampleLevel(g_sampLinear, inp.uv + float2(0.0,  invFull.y), 0);
    float4 mL = g_valleyMetaTex.SampleLevel(g_sampLinear, inp.uv + float2(-invFull.x, 0.0), 0);
    float4 mR = g_valleyMetaTex.SampleLevel(g_sampLinear, inp.uv + float2( invFull.x, 0.0), 0);

    float minSurf = min(min(mU.r, mD.r), min(mL.r, mR.r));
    float maxFar  = max(max(mU.b, mD.b), max(mL.b, mR.b));
    if (minSurf > 0.25 && maxFar <= 0.001) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float3 rd = ComputeCameraRay(inp.uv);
    if (rd.y < -0.02) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float simTime   = g_resTime.w;
    float intensity = g_visualA.x;
    int paletteId   = int(g_visualB.x + 0.5);

    float auroraAlpha = 0.0;
    float3 aurora = EvalVolumetricAurora(rd, inp.pos.xy, simTime, intensity, paletteId, 32, auroraAlpha);
    return float4(aurora, auroraAlpha);
}

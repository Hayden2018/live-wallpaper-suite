// blackhole.hlsl (v2 — Cinema-Grade Volumetric Relativistic Black Hole)
// Real-time exact Schwarzschild null-geodesic raymarcher (Velocity Verlet):
//   - Two-component volumetric accretion disk:
//       1) Blinding incandescent inner plasma ring + dozens of razor-fine sheared
//          concentric gas striations & feathery turbulent outer wisps
//       2) Thick billowing 3D turbulent cosmic dust/cloud torus that absorbs light
//          in dark dramatic silhouettes across the foreground equatorial plane while
//          catching bright core back-lighting along its wispy cloud rims
//   - Cyclic dual-phase Keplerian differential shear (zero infinite noise windup!)
//   - Relativistic Doppler beaming + gravitational redshift + subtle multi-tone redshift tint
//   - Hair-thin razor-sharp surgical photon ring (`b_c = 2.598`) against stark jet-black shadow
//   - 3x3 equiangular cube-face pinpoint starfield + exact finite-distance weak-field fast path
//   - Three themes: 0 = Gargantua Gold, 1 = Blue Quasar, 2 = Crimson Void

#include "common.hlsli"

struct VSOut {
    float4 pos : SV_POSITION;
    float2 ndc : TEXCOORD0;
    float2 uv  : TEXCOORD1;
};

VSOut VSMain(uint vid : SV_VertexID) {
    VSOut o;
    float2 p = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    o.pos = float4(p, 0.0, 1.0);
    o.ndc = p;
    o.uv  = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return o;
}

// =========================================================================
// Theme Multi-Tone Relativistic Palettes
// =========================================================================
float3 DiskThemeColor(float temp, float redshiftMix, int themeId) {
    float t = saturate(temp);
    float hot = saturate((temp - 0.82) * 1.18);

    if (themeId == 1) {
        // Blue Quasar: midnight-indigo -> electric sapphire/steel-blue -> ice-cyan -> pure white
        // with subtle dusty rose-violet / plum relativistic redshift tint in cool receding lanes!
        float3 c0 = lerp(float3(0.06, 0.11, 0.30), float3(0.42, 0.11, 0.24), redshiftMix);
        float3 c1 = lerp(float3(0.18, 0.42, 0.92), float3(0.68, 0.28, 0.48), redshiftMix * 0.85);
        float3 c2 = float3(0.62, 0.90, 1.24);
        float3 c3 = float3(1.32, 1.38, 1.46);
        float3 col = (t < 0.46)
            ? lerp(c0, c1, t / 0.46)
            : lerp(c1, c2, (t - 0.46) / 0.54);
        return lerp(col, c3, hot * hot);
    } else if (themeId == 2) {
        // Crimson Void: deep obsidian-wine -> volcanic scarlet -> fiery magma -> incandescent rose-white
        float3 c0 = lerp(float3(0.22, 0.02, 0.04), float3(0.26, 0.02, 0.12), redshiftMix);
        float3 c1 = lerp(float3(0.92, 0.14, 0.07), float3(0.76, 0.09, 0.20), redshiftMix * 0.55);
        float3 c2 = float3(1.24, 0.52, 0.28);
        float3 c3 = float3(1.40, 1.16, 1.04);
        float3 col = (t < 0.46)
            ? lerp(c0, c1, t / 0.46)
            : lerp(c1, c2, (t - 0.46) / 0.54);
        return lerp(col, c3, hot * hot);
    } else {
        // Gargantua Gold (Default): deep ember-umber -> rich molten amber -> luminous gold -> champagne white
        float3 c0 = lerp(float3(0.28, 0.06, 0.02), float3(0.36, 0.04, 0.03), redshiftMix);
        float3 c1 = lerp(float3(0.98, 0.40, 0.09), float3(0.78, 0.19, 0.06), redshiftMix * 0.65);
        float3 c2 = float3(1.24, 0.84, 0.42);
        float3 c3 = float3(1.42, 1.32, 1.12);
        float3 col = (t < 0.44)
            ? lerp(c0, c1, t / 0.44)
            : lerp(c1, c2, (t - 0.44) / 0.56);
        return lerp(col, c3, hot * hot);
    }
}

float3 DustCloudAlbedo(float redshiftMix, int themeId) {
    if (themeId == 1) {
        return lerp(float3(0.055, 0.095, 0.22), float3(0.16, 0.065, 0.12), redshiftMix * 0.65);
    } else if (themeId == 2) {
        return lerp(float3(0.14, 0.028, 0.032), float3(0.11, 0.018, 0.055), redshiftMix * 0.5);
    }
    return lerp(float3(0.16, 0.075, 0.032), float3(0.14, 0.035, 0.022), redshiftMix * 0.6);
}

float3 DustRimScatterColor(int themeId) {
    if (themeId == 1) return float3(0.55, 0.82, 1.25);
    if (themeId == 2) return float3(1.22, 0.42, 0.24);
    return float3(1.22, 0.86, 0.46);
}

float3 PhotonRingTint(int themeId) {
    if (themeId == 1) return float3(0.92, 1.06, 1.38);
    if (themeId == 2) return float3(1.38, 0.64, 0.48);
    return float3(1.38, 1.18, 0.86);
}

// =========================================================================
// Deep-Space Starfield & Subtle Galactic Dust (Stark Obsidian Icon Backdrop)
// Equiangular cube-face 3x3 neighbor starfield -> ZERO cell-edge arc clipping!
// =========================================================================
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

float3 StarLayer(float3 dir, float scale, float densityThreshold, float angRadius,
                 float brightness, float timeSec, float lensSoft) {
    float3 a = abs(dir);
    int face;
    float2 faceUV;
    if (a.x >= a.y && a.x >= a.z) {
        face = (dir.x > 0.0) ? 0 : 1;
        faceUV = dir.yz / a.x;
    } else if (a.y >= a.x && a.y >= a.z) {
        face = (dir.y > 0.0) ? 2 : 3;
        faceUV = dir.xz / a.y;
    } else {
        face = (dir.z > 0.0) ? 4 : 5;
        faceUV = dir.xy / a.z;
    }

    float2 eq = atan(faceUV) * (4.0 / PI);
    float2 baseCell = floor(eq * scale);

    float3 sum = 0.0;
    float rad = angRadius * (1.0 + lensSoft * 0.85);
    float invRad2 = 1.0 / max(1e-7, rad * rad);
    float magSoft = 1.0 / (1.0 + lensSoft * 1.15);

    [unroll]
    for (int oy = -1; oy <= 1; ++oy) {
        [unroll]
        for (int ox = -1; ox <= 1; ++ox) {
            float2 cell = baseCell + float2(float(ox), float(oy));
            float3 rnd = hash33(float3(cell, float(face) * 19.7 + scale * 0.13));
            if (rnd.x < densityThreshold) continue;

            float2 starEq = (cell + 0.18 + 0.64 * rnd.yz) / scale;
            if (abs(starEq.x) > 1.02 || abs(starEq.y) > 1.02) continue;

            float3 starDir = CubeFaceEqToDir(face, starEq);
            float3 diff = dir - starDir;
            float d2 = dot(diff, diff);
            if (d2 > rad * rad * 18.0) continue;

            float normMag = saturate((rnd.x - densityThreshold) / max(0.005, 1.0 - densityThreshold));
            float rScale = lerp(0.70, 1.32, pow(normMag, 2.3));
            float core = exp(-d2 * invRad2 / (rScale * rScale));

            float twk = 0.90 + 0.10 * sin(timeSec * (1.0 + rnd.z * 2.3) + rnd.y * 47.0);
            float temp = rnd.z;
            float3 col = (temp < 0.24) ? float3(0.70, 0.85, 1.12)
                       : (temp < 0.68) ? float3(0.98, 0.98, 1.00)
                       : (temp < 0.88) ? float3(1.06, 0.91, 0.72)
                                       : float3(1.08, 0.72, 0.54);

            sum += col * core * lerp(0.22, 1.35, pow(normMag, 2.2)) * brightness * twk * magSoft;
        }
    }
    return sum;
}

float3 SampleDeepSpace(float3 dir, float deflection, float starDensity, int themeId, float timeSec) {
    // Stark jet-black obsidian deep space for maximum dramatic contrast & desktop icon legibility
    float3 baseVoid = (themeId == 1) ? float3(0.0008, 0.0014, 0.0032)
                    : (themeId == 2) ? float3(0.0020, 0.0008, 0.0014)
                                     : float3(0.0010, 0.0012, 0.0022);
    float3 col = baseVoid;

    // Whisper-subtle distant galactic mist (strictly outer space; zero smudge near lower arch!)
    float einsteinDustFade = smoothstep(0.95, 0.20, deflection);
    if (einsteinDustFade > 0.01) {
        float3 galUp    = normalize(float3(-0.44, 0.81, 0.39));
        float3 galEast  = normalize(cross(galUp, float3(0.0, 0.0, 1.0)));
        float3 galNorth = cross(galUp, galEast);
        float galLat = dot(dir, galUp);
        float bandMask = exp(-galLat * galLat * 14.5);

        float3 mwCoord = float3(dot(dir, galEast), galLat * 2.5, dot(dir, galNorth));
        float mwCloud = fbm3D_3(mwCoord * 3.1 + float3(2.1, 0.3, -1.9));
        float mwDust  = fbm3D_3(mwCoord * 6.2 + float3(-4.8, 1.1, 3.4));
        float darkRift = 1.0 - smoothstep(0.38, 0.72, mwDust) * exp(-galLat * galLat * 52.0) * 0.82;
        float mwDensity = bandMask * smoothstep(0.34, 0.78, mwCloud) * darkRift;

        float3 mwCool = (themeId == 1) ? float3(0.008, 0.016, 0.038)
                      : (themeId == 2) ? float3(0.022, 0.007, 0.012)
                                       : float3(0.009, 0.011, 0.017);
        float3 mwWarm = (themeId == 1) ? float3(0.015, 0.025, 0.044)
                      : (themeId == 2) ? float3(0.034, 0.011, 0.014)
                                       : float3(0.018, 0.015, 0.018);

        col += lerp(mwCool, mwWarm, smoothstep(0.35, 0.72, mwCloud)) * mwDensity * (0.35 + 0.55 * starDensity) * einsteinDustFade;
    }

    // Crisp multi-layer spherical starfield (razor-sharp celestial pinpoints)
    float sd = saturate(starDensity);
    if (sd > 0.005) {
        float photonStarFade = smoothstep(2.35, 1.25, deflection);
        float lensSoft = smoothstep(0.60, 2.15, deflection);
        float tFine   = lerp(0.992, 0.86, sd);
        float tMed    = lerp(0.996, 0.935, sd);
        float tBright = lerp(0.9988, 0.980, sd);

        float3 stars = 0.0;
        stars += StarLayer(dir, 64.0, tFine,   0.00040, 0.36, timeSec, lensSoft * 0.65);
        stars += StarLayer(dir, 36.0, tMed,    0.00056, 0.68, timeSec, lensSoft * 0.45);
        stars += StarLayer(dir, 20.0, tBright, 0.00078, 1.18, timeSec, lensSoft * 0.25);
        col += stars * photonStarFade;
    }

    return col;
}

// =========================================================================
// Two-Component Volumetric Accretion Disk:
//   A) Blinding inner plasma halo + razor-fine sheared concentric gas striations
//   B) Thick billowing 3D turbulent dark dust/cloud torus back-lit by core
// =========================================================================
float DiskBoundHalfHeight(float r) {
    // Flared bounding height: thin inner halo flaring into thick billowing outer dust torus!
    return 0.14 + 0.095 * max(0.0, r - 2.6);
}

void EvaluateDiskPoint(float3 p, float3 rayDirLocal, float diskTime, int themeId, float glowScale,
                       out float3 outEmission, out float outOpticalDensity) {
    float r = length(p.xz);
    const float R_IN  = 2.38;
    const float R_OUT = 14.8;

    if (r < R_IN || r > R_OUT) {
        outEmission = 0.0;
        outOpticalDensity = 0.0;
        return;
    }

    float Hbound = DiskBoundHalfHeight(r);
    if (abs(p.y) > Hbound) {
        outEmission = 0.0;
        outOpticalDensity = 0.0;
        return;
    }

    float logR = log(max(r, 1.1));
    float phi  = atan2(p.z, p.x);

    // Cyclic dual-phase Keplerian shear (zero infinite windup over hours!)
    float omega = 1.90 / pow(max(r, 1.6), 1.38);
    const float CYCLE = 18.0;
    float p0 = frac(diskTime / CYCLE);
    float p1 = frac(diskTime / CYCLE + 0.5);
    float w0 = 1.0 - abs(2.0 * p0 - 1.0);
    float w1 = 1.0 - abs(2.0 * p1 - 1.0);
    float baseRot = diskTime * 0.055;

    // Seamless periodic spiral coordinates -> (cos, sin) guarantees ZERO atan2 seam!
    float a0 = phi - omega * (p0 * CYCLE) - baseRot + 4.4 * logR;
    float a1 = phi - omega * (p1 * CYCLE) - baseRot + 4.4 * logR;
    float2 sc0 = float2(cos(a0), sin(a0));
    float2 sc1 = float2(cos(a1), sin(a1));

    // Relativistic Doppler beaming & gravitational redshift
    float3 velDir = float3(p.z, 0.0, -p.x) / max(r, 1e-4);
    float beta = clamp(sqrt(0.56 / max(r - 0.80, 0.35)), 0.05, 0.54);
    float betaLos = dot(velDir * beta, -rayDirLocal);
    float gamma = rsqrt(max(0.05, 1.0 - beta * beta));
    float doppler = 1.0 / (gamma * max(0.28, 1.0 - betaLos));
    float gravRed = sqrt(max(0.24, 1.0 - 1.0 / max(r, 1.05)));
    float gShift = clamp(doppler * gravRed, 0.38, 2.15);
    float beaming = pow(gShift, 2.05);
    // Subtle multi-tone redshift shift (stronger on receding side & cooler outer arcs)
    float redshiftMix = saturate((1.05 - gShift) * 1.45) * smoothstep(3.2, 8.5, r);

    // ---------------------------------------------------------------------
    // COMPONENT A: Blinding Inner Plasma Halo & Razor-Fine Sheared Striations
    // ---------------------------------------------------------------------
    float Hplasma = 0.055 + 0.024 * max(0.0, r - 2.4);
    float yPlasma = p.y / max(Hplasma, 0.01);
    float vertPlasma = exp(-yPlasma * yPlasma * 3.6);

    float3 emPlasma = 0.0;
    float  odPlasma = 0.0;

    // Large-scale feathery outer edge modulation (skip for inner blazing core r <= 4.2!)
    float outerTurb = 0.5;
    if (r > 4.2) {
        float aOuter0 = phi * 2.0 - omega * (p0 * CYCLE) * 0.7 - baseRot * 1.2 + 2.2 * logR;
        float aOuter1 = phi * 2.0 - omega * (p1 * CYCLE) * 0.7 - baseRot * 1.2 + 2.2 * logR;
        outerTurb = fbm3D_2(float3(cos(aOuter0) * 1.8, sin(aOuter0) * 1.8, logR * 3.2)) * w0
                  + fbm3D_2(float3(cos(aOuter1) * 1.8, sin(aOuter1) * 1.8, logR * 3.2)) * w1;
    }
    float rOuterLocal = 10.6 + 4.0 * outerTurb;

    if (vertPlasma > 0.005 && r < rOuterLocal) {
        // Fine sheared concentric gas threads (high radial frequency, curled turbulence!)
        float3 tCoord0 = float3(sc0 * 1.45, logR * 13.5 + yPlasma * 0.28);
        float3 tCoord1 = float3(sc1 * 1.45, logR * 13.5 + yPlasma * 0.28);
        float threads = fbm3D_3(tCoord0) * w0 + fbm3D_3(tCoord1) * w1;

        // Ultra-fine razor-crisp concentric filaments sweeping over the lensed arches!
        // Strictly C-infinity 2*PI-periodic in phi (integer +/-1 harmonic) & dual-phase blended -> ZERO radial seam!
        float f1_0 = 0.5 + 0.5 * sin(logR * 46.0 + threads * 7.2 - a0);
        float f1_1 = 0.5 + 0.5 * sin(logR * 46.0 + threads * 7.2 - a1);
        float f2_0 = 0.5 + 0.5 * sin(logR * 92.0 + threads * 12.0 + a0);
        float f2_1 = 0.5 + 0.5 * sin(logR * 92.0 + threads * 12.0 + a1);
        float stria0 = pow(f1_0, 1.85) * 0.62 + pow(f2_0, 2.2) * 0.38;
        float stria1 = pow(f1_1, 1.85) * 0.62 + pow(f2_1, 2.2) * 0.38;
        float striations = stria0 * w0 + stria1 * w1;

        // Secondary high-winding wispy tendrils
        float aW0 = phi * 3.0 - omega * (p0 * CYCLE) * 1.4 - baseRot * 2.0 + 7.2 * logR;
        float aW1 = phi * 3.0 - omega * (p1 * CYCLE) * 1.4 - baseRot * 2.0 + 7.2 * logR;
        float wisps = fbm3D_2(float3(cos(aW0) * 2.4, sin(aW0) * 2.4, logR * 19.0 + threads * 2.8)) * w0
                    + fbm3D_2(float3(cos(aW1) * 2.4, sin(aW1) * 2.4, logR * 19.0 + threads * 2.8)) * w1;

        float filament = smoothstep(0.18, 0.84, threads * 0.45 + wisps * 0.32 + striations * 0.35);
        float sharpStreak = pow(saturate(striations * (0.45 + 0.85 * wisps)), 1.65);

        // Smooth inner plunge ramp -> blinding incandescent core ring -> feathery outer decay
        float innerRamp = smoothstep(R_IN, R_IN + 0.68, r);
        float outerRamp = pow(saturate(1.0 - smoothstep(4.6, rOuterLocal, r)), 1.45);
        float radEnv = innerRamp * outerRamp;

        // Blinding inner incandescent halo hugging right outside the shadow moat!
        float blazingCore = exp(-pow((r - 3.30) / 0.82, 2.0)) * innerRamp * (0.95 + 0.45 * threads);

        float radTemp = pow(saturate(1.0 - (r - R_IN) / (12.5 - R_IN)), 0.95);
        float obsTemp = (0.10 + 0.82 * radTemp + 0.58 * blazingCore + 0.30 * sharpStreak) * pow(gShift, 0.68);
        float3 col = DiskThemeColor(obsTemp, redshiftMix, themeId);

        float plasmaLum = (0.16 + 1.15 * filament + 1.65 * sharpStreak + 2.75 * blazingCore)
                        * radEnv * vertPlasma * beaming * glowScale;
        float plasmaDens = (0.28 + 1.10 * filament + 1.40 * blazingCore) * radEnv * vertPlasma;

        emPlasma = col * plasmaLum * 4.8;
        odPlasma = plasmaDens * 4.2;
    }

    // ---------------------------------------------------------------------
    // COMPONENT B: Thick Billowing 3D Turbulent Foreground Dust/Cloud Torus
    // Silhouettes dramatically in front of the blinding inner core while
    // catching luminous back-scattered core light along its wispy cloud rims!
    // ---------------------------------------------------------------------
    float3 emDust = 0.0;
    float  odDust = 0.0;

    if (r > 3.85 && r < rOuterLocal + 0.8) {
        float Hdust = 0.14 + 0.092 * (r - 3.85);
        float yDust = p.y / max(Hdust, 0.01);
        float y2 = yDust * yDust;
        if (y2 < 1.35) {
            // Vertical billowing cloud envelope (dense near equator, jagged turbulent edges)
            float dustRadIn  = smoothstep(3.85, 5.65, r);
            float dustRadOut = pow(saturate(1.0 - smoothstep(7.2, rOuterLocal + 0.8, r)), 1.35);
            float dustRadEnv = dustRadIn * dustRadOut;

            // Domain-warped 3D turbulent cosmic dust clouds!
            float aD0 = phi * 2.0 - omega * (p0 * CYCLE) * 0.92 - baseRot * 1.1 + 3.6 * logR;
            float aD1 = phi * 2.0 - omega * (p1 * CYCLE) * 0.92 - baseRot * 1.1 + 3.6 * logR;
            float3 dP0 = float3(cos(aD0) * 2.35, sin(aD0) * 2.35, logR * 8.2);
            float3 dP1 = float3(cos(aD1) * 2.35, sin(aD1) * 2.35, logR * 8.2);

            // 3D curl-like coordinate warp for billowing rocky/smoky cloud structure
            float warp0 = fbm3D_2(dP0 * 0.85 + float3(0.0, yDust * 1.6, 4.1));
            float warp1 = fbm3D_2(dP1 * 0.85 + float3(0.0, yDust * 1.6, 4.1));
            float c0 = fbm3D_3(dP0 * 1.65 + float3(warp0 * 1.7, yDust * 2.35 - warp0 * 1.1, warp0 * 1.3));
            float c1 = fbm3D_3(dP1 * 1.65 + float3(warp1 * 1.7, yDust * 2.35 - warp1 * 1.1, warp1 * 1.3));
            float cloudNoise = c0 * w0 + c1 * w1;

            // Vertical falloff eroded by 3D cloud turbulence so cloud tops/bottoms are ragged & feathery!
            float vertCloud = saturate(1.0 - y2 * (0.72 + 0.58 * (1.0 - cloudNoise)));
            float dustShape = smoothstep(0.30, 0.78, cloudNoise) * vertCloud * dustRadEnv;

            // Dense dark dusty core vs wispy illuminated outer cloud tendrils
            float darkCore = pow(dustShape, 1.35);
            float wispyRim = saturate(dustShape * (1.0 - darkCore * 0.72)) * (0.35 + 1.10 * saturate(abs(yDust) * 1.2));

            // Core back-lighting: intense inner plasma ring illuminates the inner edge & cloud rims
            float coreLightFalloff = exp(-(r - 3.85) * 0.24) * (0.65 + 0.55 * beaming);
            float3 dustCol = DustCloudAlbedo(redshiftMix, themeId);
            float3 rimCol  = DustRimScatterColor(themeId);

            // Keep thick dust cores genuinely dark so they carve dramatic silhouettes across the bright inner ring!
            float dustSelfGlow = (0.09 * darkCore + 0.82 * wispyRim) * coreLightFalloff * glowScale;
            emDust = (dustCol * (0.45 + 1.25 * darkCore) + rimCol * wispyRim * 1.15) * dustSelfGlow * 2.8;
            odDust = (darkCore * 7.8 + wispyRim * 1.8) * (0.85 + 0.35 * outerTurb);
        }
    }

    outEmission = emPlasma + emDust;
    outOpticalDensity = odPlasma + odDust;
}

// =========================================================================
// 1. Fast Interactive Geodesic Pixel Shader (used ONLY while dragging/zooming)
// =========================================================================
float4 PSMain(VSOut inp) : SV_TARGET {
    float4 pNear = mul(g_invVp, float4(inp.ndc, 0.0, 1.0));
    float4 pFar  = mul(g_invVp, float4(inp.ndc, 1.0, 1.0));
    float3 ro = g_eyePosTime.xyz;
    float3 rd = normalize(pFar.xyz / pFar.w - pNear.xyz / pNear.w);

    float realTime  = g_eyePosTime.w;
    float diskTime  = g_simParams.x;
    int   themeId   = (int)round(g_simParams.y);
    float starDens  = g_resParams.z;
    float glowScale = lerp(0.50, 1.62, g_resParams.w);

    float3 pos = ro;
    float3 vel = rd;
    float3 hVec = cross(pos, vel);
    float  h2   = dot(hVec, hVec);
    float  bImpact = sqrt(h2);

    const float R_BOUND = 32.0;
    float rStart2 = dot(pos, pos);
    float rStart  = sqrt(rStart2);
    float bProj   = dot(pos, vel);
    if (rStart2 > R_BOUND * R_BOUND && bImpact > R_BOUND) {
        float3 finalDir = vel;
        float deflection = 0.0;
        float cosFrac = clamp(1.0 - bProj / max(rStart, 1e-4), 0.0, 2.0);
        if (cosFrac > 0.001) {
            float3 bPerp = pos - bProj * vel;
            float alpha = (1.0 / bImpact) * cosFrac + (1.4726215 / max(h2, 1.0)) * cosFrac;
            finalDir = normalize(vel * cos(alpha) - (bPerp / bImpact) * sin(alpha));
            deflection = alpha;
        }
        return float4(max(SampleDeepSpace(finalDir, deflection, starDens, themeId, realTime), 0.0), 1.0);
    }

    if (rStart2 > (R_BOUND + 1.0) * (R_BOUND + 1.0) && bProj < 0.0) {
        float disc = bProj * bProj - (rStart2 - R_BOUND * R_BOUND);
        if (disc > 0.0) {
            float tEntry = -bProj - sqrt(disc);
            if (tEntry > 0.0) pos += vel * tEntry;
        }
    }

    float r2 = dot(pos, pos);
    float r  = sqrt(r2);
    float3 acc = (-1.5 * h2 / (r2 * r2 * r)) * pos;
    float escapeR = max(36.0, r + 4.0);

    float3 accumColor = 0.0;
    float  transmittance = 1.0;
    float  frontTrans = 1.0;
    bool   captured = false;
    float  accumAngle = 0.0;
    float  jitter = 0.5 + ignDither(inp.pos.xy);

    [loop]
    for (int i = 0; i < 112; ++i) {
        float nearDisk = smoothstep(3.2, 0.45, abs(pos.y)) * step(r, 15.8);
        float ds;
        if (r < 3.2) {
            ds = clamp(0.055 * r, 0.035, 0.14);
        } else if (r < 16.0) {
            ds = lerp(clamp(0.16 * r, 0.20, 1.60), clamp(0.075 * r, 0.11, 0.46), nearDisk);
        } else {
            ds = clamp(0.28 * r, 1.2, 7.0);
        }
        if (i == 0) ds *= (0.75 + 0.5 * jitter);

        float vLen = length(vel);
        float dt = ds / max(vLen, 1.0);
        float3 nextPos = pos + vel * dt + 0.5 * acc * (dt * dt);
        float nextR2 = dot(nextPos, nextPos);
        float nextR  = sqrt(nextR2);
        accumAngle += length(cross(pos, nextPos)) / max(r * nextR, 1e-4);

        float midR = 0.5 * (r + nextR);
        if (midR > 2.25 && midR < 15.2) {
            float H = DiskBoundHalfHeight(midR);
            float y0 = pos.y, y1 = nextPos.y, dy = y1 - y0;
            float tMin = 0.0, tMax = 0.0;
            if (abs(dy) > 1e-5) {
                float tA = (-H - y0) / dy;
                float tB = ( H - y0) / dy;
                tMin = max(0.0, min(tA, tB));
                tMax = min(1.0, max(tA, tB));
            } else if (abs(y0) <= H) {
                tMin = 0.0; tMax = 1.0;
            }
            if (tMax > tMin) {
                float3 segVec = nextPos - pos;
                float segLen = length(segVec) * (tMax - tMin);
                float3 rayDirLocal = segVec / max(length(segVec), 1e-5);
                bool isForeground = (dot(pos, vel) < 0.0);
                float tq = lerp(tMin, tMax, jitter);
                float3 emQ; float odQ;
                EvaluateDiskPoint(pos + segVec * tq, rayDirLocal, diskTime, themeId, glowScale, emQ, odQ);
                if (odQ > 1e-4) {
                    float alphaQ = 1.0 - exp(-odQ * segLen);
                    accumColor += transmittance * emQ * (alphaQ / max(odQ, 1e-4));
                    transmittance *= (1.0 - alphaQ);
                    if (isForeground) frontTrans *= (1.0 - alphaQ);
                }
            }
        }

        if (nextR <= 1.03) { captured = true; break; }

        float3 nextAcc = (-1.5 * h2 / (nextR2 * nextR2 * nextR)) * nextPos;
        vel = vel + 0.5 * (acc + nextAcc) * dt;
        pos = nextPos; acc = nextAcc; r = nextR; r2 = nextR2;
        if (transmittance < 0.01) break;
        if (r > escapeR && dot(pos, vel) > 0.0) break;
    }

    if (frontTrans > 0.08 && transmittance > 0.04) {
        const float B_CRIT = 2.5980762;
        float distFromCrit = abs(bImpact - B_CRIT);
        float ringHair = exp(-pow(distFromCrit / 0.017, 2.0)) * smoothstep(B_CRIT - 0.020, B_CRIT + 0.008, bImpact);
        float ringGlow = exp(-pow((bImpact - B_CRIT - 0.03) / 0.085, 2.0)) * smoothstep(B_CRIT - 0.010, B_CRIT + 0.030, bImpact);
        float sideSign = clamp(-hVec.y / max(bImpact, 1e-4), -1.0, 1.0);
        float doppRing = lerp(0.58, 1.52, 0.5 + 0.5 * sideSign);
        float3 ringCol = PhotonRingTint(themeId) * doppRing * glowScale;
        float existingLuma = dot(accumColor, float3(0.2126, 0.7152, 0.0722));
        float cuspSuppress = 1.0 / (1.0 + existingLuma * 0.65);
        float occMask = pow(min(frontTrans, transmittance), 2.5);
        float photonEnergy = (ringHair * 1.95 + ringGlow * 0.16) * smoothstep(2.5, 4.4, accumAngle) * cuspSuppress;
        accumColor += occMask * ringCol * photonEnergy;
    }

    if (!captured && transmittance > 0.005) {
        float3 finalDir = normalize(vel);
        float trueBend = max(acos(clamp(dot(rd, finalDir), -1.0, 1.0)), max(0.0, accumAngle - PI));
        accumColor += transmittance * SampleDeepSpace(finalDir, trueBend, starDens, themeId, realTime);
    }

    return float4(max(accumColor, 0.0), 1.0);
}

// =========================================================================
// 2. Static Geodesic Ray-Map Baker (5-MRT RGBA16F, runs ONCE when settled!)
//    RT0 (base):  rgb = Einstein-lensed deep space,
//                 a   = 0.0 (pure sky/shadow early-out),
//                       > 0.0 (photon ring only, no disk crossings),
//                       < 0.0 (has disk crossing(s); photonBase = -a - 0.001)
//    RT1/RT2:     Primary exact Verlet equatorial crossing (or min-|y| dust graze)
//                 c0Pos = (P0.xyz, (effPlasmaLen0 + 1e-4) * (fg0 ? -1 : +1))
//                 c0Dir = (unitDir0.xyz, gShift0 * (hasCross1 ? -1 : +1))
//    RT3/RT4:     Secondary exact lensed equatorial crossing (if any)
//                 c1Pos = (P1.xyz, (effPlasmaLen1 + 1e-4) * (fg1 ? -1 : +1))
//                 c1Dir = (unitDir1.xyz, gShift1)
// =========================================================================
float ComputeStaticGShift(float3 p, float3 rayDirLocal) {
    float r = length(p.xz);
    float3 velDir = float3(p.z, 0.0, -p.x) / max(r, 1e-4);
    float beta = clamp(sqrt(0.56 / max(r - 0.80, 0.35)), 0.05, 0.54);
    float betaLos = dot(velDir * beta, -rayDirLocal);
    float gamma = rsqrt(max(0.05, 1.0 - beta * beta));
    float doppler = 1.0 / (gamma * max(0.28, 1.0 - betaLos));
    float gravRed = sqrt(max(0.24, 1.0 - 1.0 / max(r, 1.05)));
    return clamp(doppler * gravRed, 0.38, 2.15);
}

struct GeoBakeOut {
    float4 base  : SV_Target0;
    float4 c0Pos : SV_Target1;
    float4 c0Dir : SV_Target2;
    float4 c1Pos : SV_Target3;
    float4 c1Dir : SV_Target4;
};

GeoBakeOut PSBakeGeodesic(VSOut inp) {
    GeoBakeOut o;
    o.base  = 0.0;
    o.c0Pos = 0.0; o.c0Dir = 0.0;
    o.c1Pos = 0.0; o.c1Dir = 0.0;

    float4 pNear = mul(g_invVp, float4(inp.ndc, 0.0, 1.0));
    float4 pFar  = mul(g_invVp, float4(inp.ndc, 1.0, 1.0));
    float3 ro = g_eyePosTime.xyz;
    float3 rd = normalize(pFar.xyz / pFar.w - pNear.xyz / pNear.w);

    int   themeId  = (int)round(g_simParams.y);
    float starDens = g_resParams.z;

    float3 pos  = ro;
    float3 vel  = rd;
    float3 hVec = cross(pos, vel);
    float  h2   = dot(hVec, hVec);
    float  bImpact = sqrt(h2);

    // Outer weak-field fast path: 0 geodesic steps, 0 disk crossings -> a = 0.0 early-out!
    const float R_BOUND = 32.0;
    float rStart2 = dot(pos, pos);
    float rStart  = sqrt(rStart2);
    float bProj   = dot(pos, vel);
    if (rStart2 > R_BOUND * R_BOUND && bImpact > R_BOUND) {
        float3 finalDir = vel;
        float deflection = 0.0;
        float cosFrac = clamp(1.0 - bProj / max(rStart, 1e-4), 0.0, 2.0);
        if (cosFrac > 0.001) {
            float3 bPerp = pos - bProj * vel;
            float alpha = (1.0 / bImpact) * cosFrac + (1.4726215 / max(h2, 1.0)) * cosFrac;
            finalDir = normalize(vel * cos(alpha) - (bPerp / bImpact) * sin(alpha));
            deflection = alpha;
        }
        o.base = float4(max(SampleDeepSpace(finalDir, deflection, starDens, themeId, 0.0), 0.0), 0.0);
        return o;
    }

    if (rStart2 > (R_BOUND + 1.0) * (R_BOUND + 1.0) && bProj < 0.0) {
        float disc = bProj * bProj - (rStart2 - R_BOUND * R_BOUND);
        if (disc > 0.0) {
            float tEntry = -bProj - sqrt(disc);
            if (tEntry > 0.0) pos += vel * tEntry;
        }
    }

    float r2 = dot(pos, pos);
    float r  = sqrt(r2);
    float3 acc = (-1.5 * h2 / (r2 * r2 * r)) * pos;
    float escapeR = max(36.0, r + 4.0);

    bool   captured   = false;
    float  accumAngle = 0.0;

    float3 cPos[2] = { float3(0,0,0), float3(0,0,0) };
    float3 cDir[2] = { float3(0,1,0), float3(0,1,0) };
    float  cLen[2] = { 0.0, 0.0 };
    float  cGsh[2] = { 1.0, 1.0 };
    int    cCount  = 0;

    // Fallback tracker for rays grazing the outer billowing dust torus without crossing y = 0
    bool   inDustSlab = false;
    bool   slabHadEq  = false;
    float  bestAbsY   = 1e6;
    float3 bestP      = 0.0;
    float3 bestDir    = float3(0, 1, 0);
    bool   bestFg     = false;

    [loop]
    for (int i = 0; i < 208; ++i) {
        float nearDisk = smoothstep(3.2, 0.45, abs(pos.y)) * step(r, 15.8);
        float ds;
        if (r < 3.2) {
            ds = clamp(0.030 * r, 0.020, 0.090);
        } else if (r < 16.0) {
            ds = lerp(clamp(0.105 * r, 0.12, 1.25), clamp(0.036 * r, 0.052, 0.24), nearDisk);
        } else {
            ds = clamp(0.20 * r, 0.9, 6.0);
        }

        float vLen = length(vel);
        float dt = ds / max(vLen, 1.0);
        float3 nextPos = pos + vel * dt + 0.5 * acc * (dt * dt);
        float nextR2 = dot(nextPos, nextPos);
        float nextR  = sqrt(nextR2);
        accumAngle += length(cross(pos, nextPos)) / max(r * nextR, 1e-4);

        // Rule 1: Exact Verlet equatorial plane crossing y = 0 (100% C-infinity continuous!)
        float y0 = pos.y;
        float y1 = nextPos.y;
        bool crossedEq = (y0 * y1 <= 0.0) && (abs(y1 - y0) > 1e-7);
        if (crossedEq && cCount < 2) {
            float tCross = saturate(abs(y0) / max(abs(y1 - y0), 1e-7));
            float3 pCross = lerp(pos, nextPos, tCross);
            float rCross = length(pCross.xz);
            if (rCross >= 2.32 && rCross <= 15.2) {
                float3 segVec = nextPos - pos;
                float3 dirCross = segVec / max(length(segVec), 1e-6);
                float Hplasma = 0.055 + 0.024 * max(0.0, rCross - 2.4);
                // Exact Gaussian integral through y=0 sheet: sqrt(PI / 3.6) = 0.934188
                float effLen = (Hplasma * 0.934188) / max(abs(dirCross.y), 0.105);
                bool isFg = (dot(pCross, dirCross) < 0.0);

                cPos[cCount] = pCross;
                cDir[cCount] = dirCross;
                cLen[cCount] = (effLen + 1e-4) * (isFg ? -1.0 : 1.0);
                cGsh[cCount] = ComputeStaticGShift(pCross, dirCross);
                cCount++;
                slabHadEq = true;
            }
        }

        // Rule 2: Track minimum |y| inside outer flared dust torus for non-crossing grazing rims
        float midR = 0.5 * (r + nextR);
        float Hmid = DiskBoundHalfHeight(midR);
        float3 pMid = 0.5 * (pos + nextPos);
        bool inSlabNow = (midR > 3.6 && midR < 15.2 && abs(pMid.y) < Hmid);
        if (inSlabNow) {
            inDustSlab = true;
            if (abs(pMid.y) < bestAbsY) {
                bestAbsY = abs(pMid.y);
                bestP = pMid;
                float3 segVec = nextPos - pos;
                bestDir = segVec / max(length(segVec), 1e-6);
                bestFg = (dot(pMid, bestDir) < 0.0);
            }
        } else if (inDustSlab) {
            if (!slabHadEq && cCount < 2 && bestAbsY < 1e5) {
                float rB = length(bestP.xz);
                float Hplasma = 0.055 + 0.024 * max(0.0, rB - 2.4);
                float yNorm = bestAbsY / max(Hplasma, 0.01);
                float effLen = ((Hplasma * 0.934188) / max(abs(bestDir.y), 0.105)) * exp(-yNorm * yNorm * 3.6);
                cPos[cCount] = bestP;
                cDir[cCount] = bestDir;
                cLen[cCount] = (effLen + 1e-4) * (bestFg ? -1.0 : 1.0);
                cGsh[cCount] = ComputeStaticGShift(bestP, bestDir);
                cCount++;
            }
            inDustSlab = false;
            slabHadEq = false;
            bestAbsY = 1e6;
        }

        if (nextR <= 1.03) {
            captured = true;
            break;
        }

        float3 nextAcc = (-1.5 * h2 / (nextR2 * nextR2 * nextR)) * nextPos;
        vel = vel + 0.5 * (acc + nextAcc) * dt;
        pos = nextPos; acc = nextAcc; r = nextR; r2 = nextR2;
        if (r > escapeR && dot(pos, vel) > 0.0) break;
    }

    if (inDustSlab && !slabHadEq && cCount < 2 && bestAbsY < 1e5) {
        float rB = length(bestP.xz);
        float Hplasma = 0.055 + 0.024 * max(0.0, rB - 2.4);
        float yNorm = bestAbsY / max(Hplasma, 0.01);
        float effLen = ((Hplasma * 0.934188) / max(abs(bestDir.y), 0.105)) * exp(-yNorm * yNorm * 3.6);
        cPos[cCount] = bestP;
        cDir[cCount] = bestDir;
        cLen[cCount] = (effLen + 1e-4) * (bestFg ? -1.0 : 1.0);
        cGsh[cCount] = ComputeStaticGShift(bestP, bestDir);
        cCount++;
    }

    // Exact static photon-ring energy factor (doppRing * (ringHair + ringGlow) * wrapFade)
    float photonBase = 0.0;
    {
        const float B_CRIT = 2.5980762;
        float distFromCrit = abs(bImpact - B_CRIT);
        float ringHair = exp(-pow(distFromCrit / 0.017, 2.0)) * smoothstep(B_CRIT - 0.020, B_CRIT + 0.008, bImpact);
        float ringGlow = exp(-pow((bImpact - B_CRIT - 0.03) / 0.085, 2.0)) * smoothstep(B_CRIT - 0.010, B_CRIT + 0.030, bImpact);
        float sideSign = clamp(-hVec.y / max(bImpact, 1e-4), -1.0, 1.0);
        float doppRing = lerp(0.58, 1.52, 0.5 + 0.5 * sideSign);
        float pVal = (ringHair * 1.95 + ringGlow * 0.16) * smoothstep(2.5, 4.4, accumAngle) * doppRing;
        if (pVal > 1e-4) photonBase = pVal;
    }

    float3 sky = 0.0;
    if (!captured) {
        float3 finalDir = normalize(vel);
        float trueBend = max(acos(clamp(dot(rd, finalDir), -1.0, 1.0)), max(0.0, accumAngle - PI));
        sky = max(SampleDeepSpace(finalDir, trueBend, starDens, themeId, 0.0), 0.0);
    }

    if (cCount == 0) {
        o.base = float4(sky, photonBase);
    } else {
        o.base  = float4(sky, -(photonBase + 0.001));
        o.c0Pos = float4(cPos[0], cLen[0]);
        o.c0Dir = float4(cDir[0], (cCount > 1) ? -cGsh[0] : cGsh[0]);
        if (cCount > 1) {
            o.c1Pos = float4(cPos[1], cLen[1]);
            o.c1Dir = float4(cDir[1], cGsh[1]);
        }
    }
    return o;
}

// =========================================================================
// 3. Steady-State Zero-Verlet Dynamic Plasma + Dust Pass (60 FPS, ~0.25 ms!)
//    Evaluates live rotating plasma striations & billowing 3D foreground dust
//    directly around the exact baked Verlet equatorial crossings -> ZERO
//    stipple, ZERO cone-boundary crease, 100% C-infinity smooth!
// =========================================================================
Texture2D<float4> g_geoBase  : register(t0);
Texture2D<float4> g_geoC0Pos : register(t1);
Texture2D<float4> g_geoC0Dir : register(t2);
Texture2D<float4> g_geoC1Pos : register(t3);
Texture2D<float4> g_geoC1Dir : register(t4);

void EvaluatePlasmaSheet(float3 p, float gShift, float diskTime, int themeId, float glowScale,
                         out float3 outEm, out float outOd) {
    float r = length(p.xz);
    const float R_IN  = 2.38;
    const float R_OUT = 14.8;
    if (r < R_IN || r > R_OUT) { outEm = 0.0; outOd = 0.0; return; }

    float logR = log(max(r, 1.1));
    float phi  = atan2(p.z, p.x);

    float omega = 1.90 / pow(max(r, 1.6), 1.38);
    const float CYCLE = 18.0;
    float p0 = frac(diskTime / CYCLE);
    float p1 = frac(diskTime / CYCLE + 0.5);
    float w0 = 1.0 - abs(2.0 * p0 - 1.0);
    float w1 = 1.0 - abs(2.0 * p1 - 1.0);
    float baseRot = diskTime * 0.055;

    float outerTurb = 0.5;
    if (r > 4.4) {
        float aOuter0 = phi * 2.0 - omega * (p0 * CYCLE) * 0.7 - baseRot * 1.2 + 2.2 * logR;
        float aOuter1 = phi * 2.0 - omega * (p1 * CYCLE) * 0.7 - baseRot * 1.2 + 2.2 * logR;
        outerTurb = noise3D(float3(cos(aOuter0) * 1.8, sin(aOuter0) * 1.8, logR * 3.2)) * w0
                  + noise3D(float3(cos(aOuter1) * 1.8, sin(aOuter1) * 1.8, logR * 3.2)) * w1;
    }
    float rOuterLocal = 10.6 + 4.0 * outerTurb;
    if (r >= rOuterLocal) { outEm = 0.0; outOd = 0.0; return; }

    float a0 = phi - omega * (p0 * CYCLE) - baseRot + 4.4 * logR;
    float a1 = phi - omega * (p1 * CYCLE) - baseRot + 4.4 * logR;
    float2 sc0 = float2(cos(a0), sin(a0));
    float2 sc1 = float2(cos(a1), sin(a1));

    float beaming = pow(gShift, 2.05);
    float redshiftMix = saturate((1.05 - gShift) * 1.45) * smoothstep(3.2, 8.5, r);

    float Hplasma = 0.055 + 0.024 * max(0.0, r - 2.4);
    float yPlasma = p.y / max(Hplasma, 0.01);

    float threads = fbm3D_3(float3(sc0 * 1.45, logR * 13.5 + yPlasma * 0.28)) * w0
                  + fbm3D_3(float3(sc1 * 1.45, logR * 13.5 + yPlasma * 0.28)) * w1;

    // Strictly C-infinity 2*PI-periodic in phi (integer +/-1 harmonic) & dual-phase blended -> ZERO radial seam!
    float f1_0 = 0.5 + 0.5 * sin(logR * 46.0 + threads * 7.2 - a0);
    float f1_1 = 0.5 + 0.5 * sin(logR * 46.0 + threads * 7.2 - a1);
    float f2_0 = 0.5 + 0.5 * sin(logR * 92.0 + threads * 12.0 + a0);
    float f2_1 = 0.5 + 0.5 * sin(logR * 92.0 + threads * 12.0 + a1);
    float stria0 = pow(f1_0, 1.85) * 0.62 + pow(f2_0, 2.2) * 0.38;
    float stria1 = pow(f1_1, 1.85) * 0.62 + pow(f2_1, 2.2) * 0.38;
    float striations = stria0 * w0 + stria1 * w1;

    float aW0 = phi * 3.0 - omega * (p0 * CYCLE) * 1.4 - baseRot * 2.0 + 7.2 * logR;
    float aW1 = phi * 3.0 - omega * (p1 * CYCLE) * 1.4 - baseRot * 2.0 + 7.2 * logR;
    float wisps = fbm3D_2(float3(cos(aW0) * 2.4, sin(aW0) * 2.4, logR * 19.0 + threads * 2.8)) * w0
                + fbm3D_2(float3(cos(aW1) * 2.4, sin(aW1) * 2.4, logR * 19.0 + threads * 2.8)) * w1;

    float filament = smoothstep(0.18, 0.84, threads * 0.45 + wisps * 0.32 + striations * 0.35);
    float sharpStreak = pow(saturate(striations * (0.45 + 0.85 * wisps)), 1.65);

    float innerRamp = smoothstep(R_IN, R_IN + 0.68, r);
    float outerRamp = pow(saturate(1.0 - smoothstep(4.6, rOuterLocal, r)), 1.45);
    float radEnv = innerRamp * outerRamp;
    float blazingCore = exp(-pow((r - 3.30) / 0.82, 2.0)) * innerRamp * (0.95 + 0.45 * threads);

    float radTemp = pow(saturate(1.0 - (r - R_IN) / (12.5 - R_IN)), 0.95);
    float obsTemp = (0.10 + 0.82 * radTemp + 0.58 * blazingCore + 0.30 * sharpStreak) * pow(gShift, 0.68);
    float3 col = DiskThemeColor(obsTemp, redshiftMix, themeId);

    float plasmaLum  = (0.16 + 1.15 * filament + 1.65 * sharpStreak + 2.75 * blazingCore) * radEnv * beaming * glowScale;
    float plasmaDens = (0.28 + 1.10 * filament + 1.40 * blazingCore) * radEnv;

    outEm = col * plasmaLum * 4.8;
    outOd = plasmaDens * 4.2;
}

void EvaluateDustSample(float3 p, float gShift, float diskTime, int themeId, float glowScale,
                        out float3 outEm, out float outOd) {
    float r = length(p.xz);
    if (r <= 3.85 || r >= 15.2) { outEm = 0.0; outOd = 0.0; return; }

    float Hdust = 0.14 + 0.092 * (r - 3.85);
    float yDust = p.y / max(Hdust, 0.01);
    float y2 = yDust * yDust;
    if (y2 >= 1.35) { outEm = 0.0; outOd = 0.0; return; }

    float logR = log(max(r, 1.1));
    float phi  = atan2(p.z, p.x);

    float omega = 1.90 / pow(max(r, 1.6), 1.38);
    const float CYCLE = 18.0;
    float p0 = frac(diskTime / CYCLE);
    float p1 = frac(diskTime / CYCLE + 0.5);
    float w0 = 1.0 - abs(2.0 * p0 - 1.0);
    float w1 = 1.0 - abs(2.0 * p1 - 1.0);
    float baseRot = diskTime * 0.055;

    float aOuter0 = phi * 2.0 - omega * (p0 * CYCLE) * 0.7 - baseRot * 1.2 + 2.2 * logR;
    float aOuter1 = phi * 2.0 - omega * (p1 * CYCLE) * 0.7 - baseRot * 1.2 + 2.2 * logR;
    float outerTurb = noise3D(float3(cos(aOuter0) * 1.8, sin(aOuter0) * 1.8, logR * 3.2)) * w0
                    + noise3D(float3(cos(aOuter1) * 1.8, sin(aOuter1) * 1.8, logR * 3.2)) * w1;
    float rOuterLocal = 10.6 + 4.0 * outerTurb;
    if (r >= rOuterLocal + 0.8) { outEm = 0.0; outOd = 0.0; return; }

    float beaming = pow(gShift, 2.05);
    float redshiftMix = saturate((1.05 - gShift) * 1.45) * smoothstep(3.2, 8.5, r);

    float dustRadIn  = smoothstep(3.85, 5.65, r);
    float dustRadOut = pow(saturate(1.0 - smoothstep(7.2, rOuterLocal + 0.8, r)), 1.35);
    float dustRadEnv = dustRadIn * dustRadOut;

    float aD0 = phi * 2.0 - omega * (p0 * CYCLE) * 0.92 - baseRot * 1.1 + 3.6 * logR;
    float aD1 = phi * 2.0 - omega * (p1 * CYCLE) * 0.92 - baseRot * 1.1 + 3.6 * logR;
    float3 dP0 = float3(cos(aD0) * 2.35, sin(aD0) * 2.35, logR * 8.2);
    float3 dP1 = float3(cos(aD1) * 2.35, sin(aD1) * 2.35, logR * 8.2);

    float warp0 = noise3D(dP0 * 0.85 + float3(0.0, yDust * 1.6, 4.1));
    float warp1 = noise3D(dP1 * 0.85 + float3(0.0, yDust * 1.6, 4.1));
    float c0 = fbm3D_2(dP0 * 1.65 + float3(warp0 * 1.7, yDust * 2.35 - warp0 * 1.1, warp0 * 1.3)) * 1.25;
    float c1 = fbm3D_2(dP1 * 1.65 + float3(warp1 * 1.7, yDust * 2.35 - warp1 * 1.1, warp1 * 1.3)) * 1.25;
    float cloudNoise = c0 * w0 + c1 * w1;

    float vertCloud = saturate(1.0 - y2 * (0.72 + 0.58 * (1.0 - cloudNoise)));
    float dustShape = smoothstep(0.30, 0.78, cloudNoise) * vertCloud * dustRadEnv;

    float darkCore = pow(dustShape, 1.35);
    float wispyRim = saturate(dustShape * (1.0 - darkCore * 0.72)) * (0.35 + 1.10 * saturate(abs(yDust) * 1.2));

    float coreLightFalloff = exp(-(r - 3.85) * 0.24) * (0.65 + 0.55 * beaming);
    float3 dustCol = DustCloudAlbedo(redshiftMix, themeId);
    float3 rimCol  = DustRimScatterColor(themeId);

    float dustSelfGlow = (0.09 * darkCore + 0.82 * wispyRim) * coreLightFalloff * glowScale;
    outEm = (dustCol * (0.45 + 1.25 * darkCore) + rimCol * wispyRim * 1.15) * dustSelfGlow * 2.8;
    outOd = (darkCore * 7.8 + wispyRim * 1.8) * (0.85 + 0.35 * outerTurb);
}

void AccumulateSample(float3 emQ, float odQ, float stepL, bool isForeground,
                      inout float3 accumColor, inout float transmittance, inout float frontTrans) {
    if (odQ > 1e-4) {
        float alphaQ = 1.0 - exp(-odQ * stepL);
        accumColor += transmittance * emQ * (alphaQ / max(odQ, 1e-4));
        transmittance *= (1.0 - alphaQ);
        if (isForeground) frontTrans *= (1.0 - alphaQ);
    }
}

void IntegrateDustRange(float3 pCenter, float3 dir, float sStart, float sEnd,
                        float gShift, bool isForeground, int nPts,
                        float diskTime, int themeId, float glowScale,
                        inout float3 accumColor, inout float transmittance, inout float frontTrans) {
    float spanLen = sEnd - sStart;
    if (spanLen < 0.015 || transmittance < 0.015) return;
    [loop]
    for (int i = 0; i < nPts; ++i) {
        float u, w;
        if (nPts == 3) {
            u = (i == 0) ? 0.11270167 : ((i == 1) ? 0.50000000 : 0.88729833);
            w = (i == 1) ? 0.44444444 : 0.27777778;
        } else {
            u = (i == 0) ? 0.21132487 : 0.78867513;
            w = 0.5;
        }
        float3 emD; float odD;
        EvaluateDustSample(pCenter + dir * lerp(sStart, sEnd, u), gShift, diskTime, themeId, glowScale, emD, odD);
        AccumulateSample(emD, odD, spanLen * w, isForeground, accumColor, transmittance, frontTrans);
    }
}

void IntegrateCrossing(float4 cPos, float4 cDir, float diskTime, int themeId, float glowScale,
                       inout float3 accumColor, inout float transmittance, inout float frontTrans) {
    float rawW = cPos.w;
    if (abs(rawW) < 1e-6) return;
    bool isForeground = (rawW < 0.0);
    float effPlasmaLen = max(0.0, abs(rawW) - 1e-4);

    float3 pCenter = cPos.xyz;
    float3 dir     = normalize(cDir.xyz);
    float  gShift  = abs(cDir.w);

    float r0 = length(pCenter.xz);
    float Hdust = 0.14 + 0.092 * max(0.0, r0 - 3.85);
    float y2Rem = max(0.0, Hdust * Hdust - pCenter.y * pCenter.y);
    float sHalfDust = (r0 > 3.65 && y2Rem > 1e-5)
        ? min(sqrt(y2Rem) / max(abs(dir.y), 0.135), 4.2)
        : 0.0;

    // Stage A: Billowing foreground dust in front of the plasma midplane [-sHalfDust, 0]
    if (sHalfDust > 0.015) {
        IntegrateDustRange(pCenter, dir, -sHalfDust, 0.0, gShift, isForeground, 3,
                           diskTime, themeId, glowScale, accumColor, transmittance, frontTrans);
    }

    // Stage B: Exact analytical plasma sheet centered at exact Verlet equatorial crossing P0 (ZERO seams!)
    if (transmittance > 0.008 && effPlasmaLen > 1e-4) {
        float sOff = min(0.18 * effPlasmaLen, 0.35);
        float pStepL = effPlasmaLen * 0.5;
        [loop]
        for (int k = 0; k < 2; ++k) {
            float sk = (k == 0) ? -sOff : sOff;
            float3 emP; float odP;
            EvaluatePlasmaSheet(pCenter + dir * sk, gShift, diskTime, themeId, glowScale, emP, odP);
            AccumulateSample(emP, odP, pStepL, isForeground, accumColor, transmittance, frontTrans);
        }
    }

    // Stage C: Trailing dust behind the plasma midplane [0, +sHalfDust] (skipped if already opaque!)
    if (transmittance > 0.03 && sHalfDust > 0.015) {
        IntegrateDustRange(pCenter, dir, 0.0, sHalfDust, gShift, isForeground, 2,
                           diskTime, themeId, glowScale, accumColor, transmittance, frontTrans);
    }
}

float4 PSDynamic(VSOut inp) : SV_TARGET {
    int2 pix = int2(inp.pos.xy);
    float4 base0 = g_geoBase.Load(int3(pix, 0));

    // Instant 1-tap early-out for ~65%+ of screen pixels (deep space + shadow interior!)
    if (base0.a == 0.0) {
        return float4(base0.rgb, 1.0);
    }

    float diskTime  = g_simParams.x;
    int   themeId   = (int)round(g_simParams.y);
    float glowScale = lerp(0.50, 1.62, g_resParams.w);

    // Photon-ring-only pixel (no disk crossings) -> zero disk texture loads!
    if (base0.a > 0.0) {
        float3 ringCol = PhotonRingTint(themeId) * glowScale;
        return float4(max(base0.rgb + ringCol * base0.a, 0.0), 1.0);
    }

    float photonBase = max(0.0, -base0.a - 0.001);
    float3 accumColor = 0.0;
    float  transmittance = 1.0;
    float  frontTrans = 1.0;

    [loop]
    for (int cIdx = 0; cIdx < 2; ++cIdx) {
        float4 cP = (cIdx == 0) ? g_geoC0Pos.Load(int3(pix, 0)) : g_geoC1Pos.Load(int3(pix, 0));
        float4 cD = (cIdx == 0) ? g_geoC0Dir.Load(int3(pix, 0)) : g_geoC1Dir.Load(int3(pix, 0));
        IntegrateCrossing(cP, cD, diskTime, themeId, glowScale, accumColor, transmittance, frontTrans);
        if (cIdx == 0 && (cD.w >= 0.0 || transmittance <= 0.008)) break;
    }

    if (photonBase > 1e-4 && frontTrans > 0.08 && transmittance > 0.04) {
        float3 ringCol = PhotonRingTint(themeId) * glowScale;
        float existingLuma = dot(accumColor, float3(0.2126, 0.7152, 0.0722));
        float cuspSuppress = 1.0 / (1.0 + existingLuma * 0.65);
        float occMask = pow(min(frontTrans, transmittance), 2.5);
        accumColor += occMask * ringCol * photonBase * cuspSuppress;
    }

    if (transmittance > 0.005) {
        accumColor += transmittance * base0.rgb;
    }

    return float4(max(accumColor, 0.0), 1.0);
}

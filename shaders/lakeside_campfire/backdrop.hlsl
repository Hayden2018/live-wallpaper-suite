// backdrop.hlsl
// 2-Stage Cached + Dynamic Wilderness Environment & PBR Shingle Shoreline:
//   - PSBakeReflEnv:  One-time bake of panoramic static sky + stars + Moon + mountains
//                     + pines into a 1024x256 RGBA16F reflection LUT for O(1) lake taps
//   - PSBakeBackdrop: One-time 3-MRT + SV_Depth bake of full-res static sky/mountains/
//                     pines, lake hit coordinates, and full PBR river-shingle shoreline
//                     (dual-scale 1024x1024 stones, moss, ash ring, wetness, 14-boulder
//                     shadows & contact AO, nocturnal ambient + moonlight)
//   - PSBackdrop:     Ultra-fast steady-state 60 FPS dynamic pass (~0.10 ms @ 1080p!)
//                     combining cached sky + live Faint Aurora / shooting stars,
//                     rippled lake reflections + 3-lobe firelight + slender silver
//                     moonlight column, and real-time flickering firelight PBR shading!

#include "common.hlsli"

// Bake-pass textures
Texture2D<float4> tMoonAlbedo       : register(t0);
Texture2D<float4> tShoreAlbedoRough : register(t1);
Texture2D<float4> tShoreNormalAO    : register(t2);

// Dynamic-pass cached textures
Texture2D<float4> tCache0           : register(t3);
Texture2D<float4> tCache1           : register(t4);
Texture2D<float4> tCache2           : register(t5);
Texture2D<float>  tStaticDepth      : register(t6);
Texture2D<float4> tReflEnv          : register(t7);

SamplerState      sLinear           : register(s0);
SamplerState      sAnisoWrap        : register(s1);

FullscreenVSOut VSBackdrop(uint vid : SV_VertexID) {
    return FullscreenTriangleVS(vid);
}

// -------------------------------------------------------------------------
// Distant Alpine Mountain Ridge & Organic 3-Row Conifer Skyline
// -------------------------------------------------------------------------
float RidgeNoise1D(float x) {
    float i = floor(x);
    float f = frac(x);
    float u = f * f * (3.0 - 2.0 * f);
    return lerp(Hash11(i), Hash11(i + 1.0), u);
}

float MountainProfile(float az, float freq, float seed) {
    float h = 0.0;
    float amp = 0.54;
    float f = freq;
    [unroll]
    for (int i = 0; i < 6; ++i) {
        float n = RidgeNoise1D(az * f + seed * (1.7 + i * 2.3));
        float ridge = 1.0 - abs(n * 2.0 - 1.0);
        h += amp * ridge * ridge;
        f *= 2.18;
        amp *= 0.47;
    }
    return h;
}

float PineRow(float az, float freq, float seed, float maxH) {
    float x = az * freq + seed * 17.3;
    float cell = floor(x);
    float f = frac(x) - 0.5;
    float r1 = Hash11(cell * 13.7 + seed * 5.1);
    float r2 = Hash11(cell * 29.3 + seed * 9.7);
    float r3 = Hash11(cell * 53.1 + seed * 2.3);
    float clump = 0.52 + 0.48 * RidgeNoise1D(az * (freq * 0.14) + seed * 3.9);
    float shift = (r2 - 0.5) * 0.44;
    float local = f - shift;
    float width = 0.24 + 0.26 * r3;
    float dist = abs(local) / width;
    if (dist >= 1.0) return 0.0;
    float spire = pow(saturate(1.0 - dist), 0.72);
    float bough = 0.78 + 0.22 * sin(spire * (14.0 + 12.0 * r1) + r2 * 20.0)
                * (0.65 + 0.35 * sin(local * 45.0 + seed * 11.0));
    return maxH * (0.35 + 0.65 * r1 * r1) * clump * spire * bough;
}

float PineTreeCanopy(float az) {
    float baseForest = 0.007 + 0.006 * RidgeNoise1D(az * 7.5 + 1.2) + 0.003 * RidgeNoise1D(az * 19.0 + 4.3);
    float rA = PineRow(az, 43.0, 1.1, 0.028);
    float rB = PineRow(az, 67.0, 3.7, 0.022);
    float rC = PineRow(az, 103.0, 7.3, 0.016);
    return baseForest + max(rA, max(rB, rC));
}

// -------------------------------------------------------------------------
// Shear-Free Equiangular Cube-Face 3D Pinpoint Starfield
// -------------------------------------------------------------------------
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

float3 EvalCubeStarLayer(float3 dir, float scale, float baseThresh, float mwBoost,
                         float brightness, float pixelAng, float elev) {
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
    float2 grid = eq * scale;
    float2 baseCell = floor(grid);
    float thresh = max(0.70, baseThresh - mwBoost);

    float3 sum = float3(0.0, 0.0, 0.0);
    [loop]
    for (int oy = -1; oy <= 1; ++oy) {
        [loop]
        for (int ox = -1; ox <= 1; ++ox) {
            float2 cell = baseCell + float2((float)ox, (float)oy);
            float3 rnd = Hash33(float3(cell, (float)face * 19.7 + scale));
            if (rnd.x < thresh) continue;

            float2 starEq = (cell + 0.16 + 0.68 * rnd.yz) / scale;
            if (abs(starEq.x) > 1.02 || abs(starEq.y) > 1.02) continue;

            float3 starDir = CubeFaceEqToDir(face, starEq);
            float pxDist = length(dir - starDir) / max(pixelAng, 1e-5);
            if (pxDist > 4.2) continue;

            float normMag = saturate((rnd.x - thresh) / max(1.0 - thresh, 0.001));
            float radiusPx = lerp(0.48, 1.12, pow(normMag, 3.0));
            float core = exp(-(pxDist * pxDist) / (radiusPx * radiusPx));
            float halo = exp(-(pxDist * pxDist) / (radiusPx * radiusPx * 5.0)) * 0.14 * smoothstep(0.74, 1.0, normMag);

            float scint = lerp(0.18, 0.05, smoothstep(0.06, 0.50, elev));
            float twinkle = (1.0 - scint) + scint * sin(rnd.z * 62.8);

            float3 sCol;
            if (rnd.z < 0.28)      sCol = float3(0.72, 0.85, 1.00);
            else if (rnd.z < 0.78) sCol = float3(0.96, 0.97, 1.00);
            else                   sCol = float3(1.00, 0.86, 0.68);

            float lum = lerp(0.18, 1.45, pow(normMag, 2.7));
            sum += sCol * (core + halo) * lum * twinkle * brightness;
        }
    }
    return sum;
}

// -------------------------------------------------------------------------
// NASA LRO Realistic Full Moon
// -------------------------------------------------------------------------
float3 ShadeNasaLunarSurface(float2 local, float mb) {
    float tilt = 0.105;
    float ct = cos(tilt), st = sin(tilt);
    float2 tilted = float2(local.x * ct - local.y * st, local.x * st + local.y * ct);

    float r2 = dot(tilted, tilted);
    float zSphere = sqrt(saturate(1.0 - r2));

    float lon = atan2(tilted.x, max(zSphere, 1e-4));
    float lat = asin(clamp(tilted.y, -1.0, 1.0));
    float2 lroUV = float2(0.5 + lon / TWO_PI, 0.5 - lat / PI);

    float3 nasaSrgb = tMoonAlbedo.SampleLevel(sLinear, lroUV, 0).rgb;
    float3 nasaLin  = pow(saturate(nasaSrgb), 2.2);
    float lum = dot(nasaLin, float3(0.2126, 0.7152, 0.0722));

    float shapedLum = pow(saturate(lum * 1.48), 1.56);
    float3 mineralTint = lerp(float3(1.0, 1.0, 1.0), nasaLin / max(lum, 0.02), 0.28);
    float3 surface = mineralTint * shapedLum * float3(0.95, 0.98, 1.05);

    float rimGlow = pow(saturate(1.0 - zSphere), 3.2) * 0.16;
    float gentleFalloff = lerp(0.86, 1.02, pow(max(zSphere, 1e-4), 0.18));
    surface = surface * gentleFalloff + float3(0.76, 0.85, 0.98) * rimGlow;

    float3 airglowVeil = float3(0.022, 0.036, 0.064);
    return surface * (0.94 * mb) + airglowVeil;
}

float3 EvalNasaMoonSky(float2 screenUV, out float discMask) {
    float aspect = gCamRight.w;
    float2 mCenter = gMoonScreen.xy;
    float  discRad = gMoonScreen.z;
    float  mb      = max(gMoonScreen.w, 0.5);

    float2 discDelta = float2((screenUV.x - mCenter.x) * aspect, mCenter.y - screenUV.y);
    float distUV = length(discDelta);

    float aaUV = max(1.15 * gResolution.w, 0.0005);
    discMask = smoothstep(discRad + aaUV, discRad - aaUV, distUV);

    float edgeUV = max(distUV - discRad, 0.0);
    float rimBloom    = exp(-edgeUV / (discRad * 0.17)) * 0.19 * mb;
    float coronaTight = exp(-edgeUV / (discRad * 0.68)) * 0.10 * mb;
    float coronaMist  = exp(-edgeUV / (discRad * 2.50)) * 0.042 * mb;
    float3 coronaCol  = float3(0.86, 0.91, 1.00) * rimBloom
                      + float3(0.66, 0.78, 0.96) * coronaTight
                      + float3(0.38, 0.56, 0.84) * coronaMist;

    if (discMask <= 0.0001) return coronaCol;

    float2 local = discDelta / max(discRad, 1e-5);
    float3 surface = ShadeNasaLunarSurface(local, mb);
    return surface * discMask + coronaCol * (1.0 - discMask);
}

float3 EvalNasaMoonReflected(float3 reflDir, out float discMask) {
    float3 moonDir = normalize(gMoonDir.xyz);
    float mb = max(gMoonScreen.w, 0.5);
    float cosA = dot(reflDir, moonDir);
    float ang = acos(clamp(cosA, -1.0, 1.0));
    float moonAngR = gMoonScreen.z * gCamUp.w * 2.0;

    discMask = smoothstep(moonAngR * 1.08, moonAngR * 0.92, ang);
    float edgeAng = max(ang - moonAngR, 0.0);
    float3 coronaCol = float3(0.84, 0.90, 1.00) * exp(-edgeAng / max(moonAngR * 0.22, 1e-4)) * 0.055 * mb
                     + float3(0.58, 0.74, 0.96) * exp(-edgeAng / max(moonAngR * 0.95, 1e-4)) * 0.020 * mb;

    if (discMask <= 0.001) return coronaCol;

    float3 mRight = normalize(cross(float3(0.0, 1.0, 0.0), moonDir));
    float3 mUp    = cross(moonDir, mRight);
    float2 local  = float2(dot(reflDir, mRight), dot(reflDir, mUp)) / max(moonAngR, 1e-4);
    if (dot(local, local) > 1.0) local = normalize(local);
    float3 surf = ShadeNasaLunarSurface(local, mb) * 0.42;
    return surf * discMask + coronaCol * (1.0 - discMask);
}

// -------------------------------------------------------------------------
// Static Night Sky (baked once on Init/Resize/Mood/Stars/MoonPosX)
// -------------------------------------------------------------------------
float3 EvalStaticNightSky(float3 dir, float2 screenUV, bool isReflection, float pixelAng) {
    float starSlider = gSettings.y;
    int mood = (int)round(gSettings.w);

    float yUp = max(dir.y, 0.0);
    float az  = atan2(dir.x, -dir.z);

    float3 zenithCol  = float3(0.0014, 0.0034, 0.0095);
    float3 midSkyCol  = float3(0.0042, 0.0100, 0.0235);
    float3 horizCol   = float3(0.0125, 0.0230, 0.0440);

    if (mood == 1) {
        zenithCol = float3(0.0028, 0.0066, 0.0180);
        midSkyCol = float3(0.0082, 0.0180, 0.0410);
        horizCol  = float3(0.0205, 0.0365, 0.0660);
    } else if (mood == 2) {
        zenithCol = float3(0.0014, 0.0042, 0.0110);
        midSkyCol = float3(0.0040, 0.0115, 0.0245);
        horizCol  = float3(0.0100, 0.0250, 0.0420);
    }

    float3 col = lerp(horizCol, midSkyCol, smoothstep(0.0, 0.25, yUp));
    col = lerp(col, zenithCol, smoothstep(0.18, 0.78, yUp));

    float airglow = exp(-yUp * 14.0) * (0.65 + 0.35 * sin(az * 1.4 + 0.8));
    col += float3(0.0085, 0.0165, 0.0300) * airglow;

    float moonWashout = 1.0;
    if (mood == 1 && gMoonDir.w > 0.5) {
        float3 mDir = normalize(gMoonDir.xyz);
        float mDot = max(dot(dir, mDir), 0.0);
        col += float3(0.022, 0.038, 0.072) * pow(mDot, 4.5);
        moonWashout = 1.0 - 0.88 * pow(mDot, 16.0);
    }

    float3 galN = normalize(float3(0.69, 0.61, 0.38));
    float3 galU = normalize(cross(float3(0.0, 1.0, 0.0), galN));
    float3 galV = cross(galN, galU);

    float lon = atan2(dot(dir, galV), dot(dir, galU));
    float lat = dot(dir, galN) - 0.038 * sin(lon * 2.4 - 0.5);
    float mwBandMask = exp(-lat * lat * 32.0);
    float mwDustAbsorb = 1.0;

    float mwStrength = (0.08 + 0.96 * starSlider) * ((mood == 1) ? 0.20 : ((mood == 2) ? 0.42 : 1.00));
    if (mwStrength > 0.02) {
        float2 galCoord = float2(lon * 3.0, lat * 4.0);
        float n1 = Fbm2D(galCoord * 0.95 + float2(2.4, -1.1), 5);
        float n2 = Fbm2D(galCoord * 2.10 + float2(-4.2, 3.7) + float2(n1 * 0.85, -n1 * 0.65), 4);
        float n3 = Fbm2D(galCoord * 4.20 + float2(1.9, -5.3) + n2 * 0.45, 4);

        float broadBand = exp(-lat * lat * 22.0);
        float innerBand = exp(-lat * lat * 68.0);

        float coreAz = az - 0.14;
        float coreEl = yUp - 0.27;
        float coreBulge = exp(-(coreAz * coreAz * 3.2 + coreEl * coreEl * 18.0));

        float riftWarp = (Fbm2D(galCoord * 1.55 + float2(0.7, 5.2), 4) - 0.5) * 0.10;
        float riftCore = exp(-pow((lat + riftWarp) * 24.0, 2.0));
        float riftBranch = smoothstep(0.48, 0.80, n2) * exp(-pow((lat - 0.035 - riftWarp * 0.6) * 24.0, 2.0));
        mwDustAbsorb = saturate(1.0 - (riftCore * (0.65 + 0.30 * n3) + riftBranch * 0.52));

        float iconCalm = 0.35 + 0.65 * smoothstep(-0.48, -0.05, az);
        float starCloud = (broadBand * (0.24 + 0.62 * n1) + innerBand * (0.48 + 0.82 * n2 * n1))
                        * (0.62 + 1.18 * coreBulge) * smoothstep(0.03, 0.17, yUp) * iconCalm;

        float3 outerArmCol = float3(0.085, 0.135, 0.265);
        float3 coreWarmCol = float3(0.285, 0.215, 0.155);
        float3 nebSubtle   = float3(0.210, 0.105, 0.185) * smoothstep(0.58, 0.86, n3) * coreBulge;
        float3 mwColor = lerp(outerArmCol, coreWarmCol, saturate(coreBulge * 0.82 + innerBand * 0.32)) + nebSubtle;

        col += mwColor * starCloud * mwDustAbsorb * 0.165 * mwStrength * moonWashout;
    }

    float starVis = (0.14 + 0.96 * starSlider) * smoothstep(0.015, 0.12, yUp) * moonWashout;
    if (starVis > 0.01) {
        float mwPinBoost = mwBandMask * mwDustAbsorb * (0.045 * mwStrength);
        float d0 = lerp(0.986, 0.928, starSlider);
        float d1 = lerp(0.976, 0.892, starSlider);

        col += EvalCubeStarLayer(dir, isReflection ? 22.0 : 26.0, d0, mwPinBoost * 0.6, 1.05, pixelAng, yUp) * starVis;
        if (!isReflection) {
            col += EvalCubeStarLayer(dir, 58.0, d1, mwPinBoost * 1.4, 0.54, pixelAng, yUp) * starVis;
            if (mwBandMask * mwStrength > 0.06) {
                float d2 = lerp(0.988, 0.915, starSlider);
                col += EvalCubeStarLayer(dir, 118.0, d2, mwPinBoost * 2.2, 0.32 * mwBandMask * mwDustAbsorb * mwStrength, pixelAng, yUp) * starVis;
            }
        }
    }

    if (mood == 1 && gMoonDir.w > 0.5) {
        float discMask = 0.0;
        float3 moonCol = isReflection ? EvalNasaMoonReflected(dir, discMask)
                                      : EvalNasaMoonSky(screenUV, discMask);
        col = lerp(col, float3(0.0, 0.0, 0.0), discMask) + moonCol;
    }

    return col;
}

// -------------------------------------------------------------------------
// Dynamic Sky Overlays (only evaluated for Faint Aurora mood or active meteors!)
// -------------------------------------------------------------------------
float3 EvalFaintAurora(float3 dir) {
    float yUp = max(dir.y, 0.0);
    float aurBand = smoothstep(0.06, 0.14, yUp) * (1.0 - smoothstep(0.28, 0.46, yUp));
    if (aurBand <= 0.001) return float3(0.0, 0.0, 0.0);

    float time = gEyePosTime.w;
    float starSlider = gSettings.y;
    float az = atan2(dir.x, -dir.z);
    float3 aurAcc = float3(0.0, 0.0, 0.0);

    [unroll]
    for (int i = 0; i < 3; ++i) {
        float fi = (float)i;
        float baseElev = 0.125 + fi * 0.042;
        float wave = sin(az * (2.2 + fi * 0.5) + time * (0.14 + fi * 0.04) + fi * 2.2) * 0.026
                   + sin(az * 5.0 - time * 0.20 + fi * 4.1) * 0.011;
        float aboveBase = yUp - (baseElev + wave);
        float vProfile = smoothstep(-0.010, 0.014, aboveBase) * exp(-max(0.0, aboveBase) * (12.5 - fi * 1.5));
        float rayFold = pow(0.5 + 0.5 * sin(az * (24.0 + fi * 8.0) + wave * 36.0 - time * 0.35 + fi * 3.1), 1.9);
        float finePillar = 0.45 + 0.55 * Noise2D(float2(az * 44.0 + wave * 18.0 + time * 0.12, fi * 9.1 + aboveBase * 3.0));
        float ribbon = vProfile * (0.32 + 0.68 * rayFold) * finePillar;

        float altT = saturate(aboveBase / 0.15);
        float3 greenCol  = float3(0.07, 0.76, 0.50);
        float3 violetCol = float3(0.36, 0.13, 0.60);
        float3 cCol = lerp(greenCol, violetCol, smoothstep(0.32, 0.92, altT));
        aurAcc += cCol * ribbon * (0.18 - fi * 0.025);
    }
    float iconCalm = 0.38 + 0.62 * smoothstep(-0.55, 0.08, az);
    return aurAcc * aurBand * iconCalm * (0.85 + 0.20 * starSlider);
}

float3 EvalMeteors(float3 dir) {
    float time = gEyePosTime.w;
    float yUp = max(dir.y, 0.0);
    float az = atan2(dir.x, -dir.z);
    float elev = asin(clamp(dir.y, -1.0, 1.0));
    float2 pt = float2(az, elev);
    float3 acc = float3(0.0, 0.0, 0.0);

    [unroll]
    for (int m = 0; m < 3; ++m) {
        float4 met = gMeteors[m];
        float age = time - met.z;
        if (age > 0.0 && age < 1.25 && met.z > -10.0) {
            float life = age / 1.25;
            float2 startAE = met.xy;
            float ang = met.w;
            float2 velDir = float2(cos(ang), sin(ang));
            float travel = 0.52 * (1.0 - pow(saturate(1.0 - life), 1.65));
            float2 head = startAE + velDir * travel;
            float tailLen = lerp(0.18, 0.04, life);
            float2 tail = head - velDir * tailLen;

            float2 seg = head - tail;
            float segLen2 = max(dot(seg, seg), 1e-6);
            float proj = saturate(dot(pt - tail, seg) / segLen2);
            float2 closest = tail + seg * proj;
            float d = length(pt - closest);

            float width = lerp(0.00045, 0.00145, proj);
            float streak = exp(-(d * d) / (width * width)) * pow(proj, 2.1);
            float headGlow = exp(-dot(pt - head, pt - head) / (0.0024 * 0.0024)) * 1.25;
            float fadeEnv = sin(life * PI) * smoothstep(0.02, 0.12, yUp);
            float3 metCol = lerp(float3(0.62, 0.84, 1.0), float3(1.0, 0.97, 0.90), proj);
            acc += metCol * (streak * 2.3 + headGlow * 1.5) * fadeEnv;
        }
    }
    return acc;
}

// -------------------------------------------------------------------------
// Distant Mountain Ridges + Far-Shore Pine Forest Silhouette
// -------------------------------------------------------------------------
float3 ApplyMountainsAndPines(float3 skyCol, float3 dir, out float skyUnoccluded) {
    int mood = (int)round(gSettings.w);
    float az = atan2(dir.x, -dir.z);
    float elev = dir.y;

    float farH  = 0.050 + 0.120 * MountainProfile(az, 1.45, 1.2) * (0.72 + 0.28 * cos(az * 1.4 - 0.3));
    float midH  = 0.028 + 0.086 * MountainProfile(az + 0.65, 2.05, 4.7);
    float pineH = PineTreeCanopy(az) + 0.011 * MountainProfile(az - 0.4, 2.9, 8.1);

    float3 ridgeFar  = (mood == 1) ? float3(0.011, 0.019, 0.036) : ((mood == 2) ? float3(0.007, 0.016, 0.026) : float3(0.007, 0.013, 0.026));
    float3 valleyFog = (mood == 1) ? float3(0.022, 0.036, 0.062) : ((mood == 2) ? float3(0.012, 0.026, 0.038) : float3(0.012, 0.021, 0.038));
    float3 ridgeMid  = (mood == 1) ? float3(0.007, 0.013, 0.025) : ((mood == 2) ? float3(0.005, 0.011, 0.018) : float3(0.005, 0.009, 0.018));
    float3 pineCol   = (mood == 1) ? float3(0.004, 0.008, 0.015) : float3(0.003, 0.006, 0.011);

    float3 col = skyCol;
    float aa = 0.0020;

    float farMask = 1.0 - smoothstep(farH - aa, farH + aa, elev);
    if (farMask > 0.001) {
        float valleyPool = exp(-max(elev, 0.0) * 18.0);
        float3 fCol = lerp(ridgeFar, valleyFog, valleyPool * 0.65);
        if (mood == 1 && gMoonDir.w > 0.5) {
            float moonAz = atan2(gMoonDir.x, -gMoonDir.z);
            float azAlign = exp(-pow(az - moonAz, 2.0) * 2.2);
            float moonRim = smoothstep(farH - 0.008, farH, elev) * (0.14 + 0.34 * azAlign);
            fCol += float3(0.026, 0.040, 0.068) * moonRim;
        }
        col = lerp(col, fCol, farMask);
    }

    float midMask = 1.0 - smoothstep(midH - aa, midH + aa, elev);
    if (midMask > 0.001) {
        float mist = exp(-max(elev, 0.0) * 28.0) * 0.36;
        float3 mCol = lerp(ridgeMid, valleyFog * 0.72, mist);
        col = lerp(col, mCol, midMask);
    }

    float pineMask = 1.0 - smoothstep(pineH - aa * 0.7, pineH + aa * 0.7, elev);
    if (pineMask > 0.001) {
        float mistBase = exp(-max(elev, 0.0) * 58.0) * 0.16;
        col = lerp(col, pineCol + ridgeMid * mistBase, pineMask);
    }

    skyUnoccluded = saturate((1.0 - farMask) * (1.0 - midMask) * (1.0 - pineMask));
    return col;
}

// -------------------------------------------------------------------------
// BAKE PASS 1: Panoramic Reflected Static Sky + Mountains + Pines LUT (1024x256)
// -------------------------------------------------------------------------
float4 PSBakeReflEnv(FullscreenVSOut input) : SV_Target {
    float az   = (input.uv.x - 0.5) * 3.30;
    float elev = input.uv.y * 0.85;
    float ce = cos(elev);
    float3 dir = normalize(float3(sin(az) * ce, sin(elev), -cos(az) * ce));

    float3 sky = EvalStaticNightSky(dir, float2(0.5, 0.5), true, 0.0022);
    float unocc = 0.0;
    float3 col = ApplyMountainsAndPines(sky, dir, unocc);
    return float4(col, unocc);
}

// -------------------------------------------------------------------------
// BAKE PASS 2: Full-Res 3-MRT + SV_Depth Static Scene & PBR Shoreline Cache
// -------------------------------------------------------------------------
struct BakeBackdropOut {
    float4 rt0   : SV_Target0;
    float4 rt1   : SV_Target1;
    float4 rt2   : SV_Target2;
    float  depth : SV_Depth;
};

BakeBackdropOut PSBakeBackdrop(FullscreenVSOut input) {
    BakeBackdropOut o;
    o.rt0 = float4(0, 0, 0, 0);
    o.rt1 = float4(0, 0, 0, 0);
    o.rt2 = float4(0, 0, 0, 0);
    o.depth = 0.99999;

    float3 eye = gEyePosTime.xyz;
    float3 dir = ReconstructWorldRay(input.uv);
    float pixelAng = max(max(length(ddx(dir)), length(ddy(dir))), 0.00045);

    if (dir.y >= -0.0005) {
        float3 sky = EvalStaticNightSky(dir, input.uv, false, pixelAng);
        float skyUnocc = 1.0;
        float3 finalSky = ApplyMountainsAndPines(sky, dir, skyUnocc);
        o.rt0 = float4(finalSky, -skyUnocc); // a <= 0.25 -> SKY/MOUNTAIN/PINE
        o.depth = 0.99999;
        return o;
    }

    float tWater = -eye.y / min(dir.y, -1e-5);
    float3 hitWater = eye + dir * tWater;

    bool hitShore = false;
    float tHit = tWater;
    float3 hitPos = hitWater;

    if (hitWater.z > -3.2) {
        float tStart = max(0.25, (0.55 - eye.y) / min(dir.y, -1e-5));
        float tEnd   = min(tWater + 2.2, 26.0);
        float prevT = tStart;
        float prevDiff = (eye.y + dir.y * tStart) - ShoreHeight((eye + dir * tStart).xz);

        [loop]
        for (int s = 1; s <= 18; ++s) {
            float t = lerp(tStart, tEnd, (float)s / 18.0);
            float3 p = eye + dir * t;
            float sh = ShoreHeight(p.xz);
            float diff = p.y - sh;
            if (diff <= 0.0 && prevDiff > 0.0) {
                float a = prevT, b = t;
                [loop]
                for (int k = 0; k < 4; ++k) {
                    float m = 0.5 * (a + b);
                    float3 pm = eye + dir * m;
                    if (pm.y - ShoreHeight(pm.xz) <= 0.0) b = m;
                    else a = m;
                }
                tHit = b;
                hitPos = eye + dir * tHit;
                if (hitPos.z > ShoreEdgeZ(hitPos.x)) {
                    hitShore = true;
                }
                break;
            }
            prevT = t;
            prevDiff = diff;
        }
    }

    if (!hitShore) {
        float dEdge = max(0.0, ShoreEdgeZ(hitWater.x) - hitWater.z);
        o.rt0 = float4(hitWater.x, hitWater.z, dEdge, 1.0); // a == 1.0 -> LAKE
        float4 clipP = mul(gViewProj, float4(hitWater, 1.0));
        o.depth = saturate(clipP.z / clipP.w);
        return o;
    }

    // SHORELINE: bake static PBR shingle surface, boulder shadows, contact AO, & nocturnal ambient/moonlight!
    int mood = (int)round(gSettings.w);
    float edgeZ = ShoreEdgeZ(hitPos.x);
    float dShore = max(0.0, hitPos.z - edgeZ);

    float eps = 0.05;
    float hC = ShoreHeight(hitPos.xz);
    float hX = ShoreHeight(hitPos.xz + float2(eps, 0.0));
    float hZ = ShoreHeight(hitPos.xz + float2(0.0, eps));
    float3 macroN = normalize(float3(hC - hX, eps, hC - hZ));

    float2 uvA = hitPos.xz * 0.62;
    float2x2 rotB = float2x2(0.819, -0.574, 0.574, 0.819);
    float2 uvB = mul(rotB, hitPos.xz) * 1.18 + float2(0.37, 0.61);

    float4 albR_A = tShoreAlbedoRough.Sample(sAnisoWrap, uvA);
    float4 nrmA_A = tShoreNormalAO.Sample(sAnisoWrap, uvA);
    float4 albR_B = tShoreAlbedoRough.Sample(sAnisoWrap, uvB);
    float4 nrmA_B = tShoreNormalAO.Sample(sAnisoWrap, uvB);

    float patchMix = smoothstep(0.26, 0.76, Fbm2D(hitPos.xz * 0.75 + float2(2.3, -1.4), 3));
    float3 albedo = lerp(albR_A.rgb, albR_B.rgb, patchMix * 0.58);
    float rough   = lerp(albR_A.a,   albR_B.a,   patchMix * 0.58);
    float pebAO   = lerp(nrmA_A.a,   nrmA_B.a,   patchMix * 0.55);

    float3 tN_A = float3(nrmA_A.xy * 2.0 - 1.0, max(0.15, nrmA_A.z));
    float3 tN_B = float3(nrmA_B.xy * 2.0 - 1.0, max(0.15, nrmA_B.z));
    float2 tNB_rot = float2(tN_B.x * 0.819 + tN_B.y * 0.574, -tN_B.x * 0.574 + tN_B.y * 0.819);
    float2 nXZ = lerp(tN_A.xy, tNB_rot, patchMix * 0.50);
    float3 N = normalize(macroN + float3(nXZ.x * 1.15, 0.0, nXZ.y * 1.15));

    float rFire = length(hitPos.xz - gFireState.xz);
    float mossPatch = smoothstep(0.62, 0.86, Fbm2D(hitPos.xz * 1.85 + float2(-3.1, 4.7), 3))
                    * smoothstep(1.85, 3.1, rFire) * smoothstep(0.35, 1.1, dShore) * (1.0 - pebAO * 0.65);
    albedo = lerp(albedo, float3(0.024, 0.042, 0.022), mossPatch * 0.55);

    float ashNoise = Fbm2D(hitPos.xz * 2.8 + float2(1.4, -2.2), 3);
    float charRing = exp(-rFire * rFire * 0.42) * (0.65 + 0.50 * ashNoise);
    float greyAsh  = exp(-pow((rFire - 1.05) / 0.55, 2.0)) * smoothstep(0.42, 0.78, ashNoise) * (1.0 - pebAO * 0.4);
    albedo = lerp(albedo, float3(0.014, 0.012, 0.011), saturate(charRing * 0.82));
    albedo = lerp(albedo, float3(0.072, 0.068, 0.065), saturate(greyAsh * 0.48));
    rough  = lerp(rough, 0.94, saturate(charRing * 0.75 + greyAsh * 0.5));

    float lapWave = 0.05 * sin(hitPos.x * 2.4) + 0.02 * cos(hitPos.x * 5.1);
    float wetness = 1.0 - smoothstep(0.02, 0.62 + lapWave, dShore);
    wetness = saturate(wetness + (1.0 - pebAO) * 0.25 * (1.0 - smoothstep(0.3, 1.0, dShore)));
    albedo *= lerp(1.0, 0.34, wetness);
    rough   = lerp(rough, 0.11, wetness * 0.92);

    float2 shAO = ComputeStoneRingShadowAndAO(hitPos);
    float shadow    = shAO.x;
    float boulderAO = shAO.y;
    float totalAO   = pebAO * boulderAO;

    float3 skyAmb = (mood == 1) ? float3(0.026, 0.044, 0.078)
                  : ((mood == 2) ? float3(0.014, 0.032, 0.038) : float3(0.011, 0.019, 0.036));
    float3 staticCol = albedo * skyAmb * (0.45 + 0.55 * saturate(N.y)) * totalAO;

    float3 V = -dir;
    float ndv = saturate(dot(N, V));

    if (mood == 1 && gMoonDir.w > 0.5) {
        float3 mL = normalize(gMoonDir.xyz);
        float mNdl = saturate(dot(N, mL));
        float3 mH = normalize(mL + V);
        float mExp = lerp(18.0, 180.0, 1.0 - rough);
        float mSpec = pow(saturate(dot(N, mH)), mExp) * lerp(0.04, 0.65, 1.0 - rough);
        staticCol += (albedo * mNdl * 0.45 + mSpec * (0.25 + 0.75 * wetness)) * float3(0.58, 0.74, 0.98) * boulderAO;
    }

    if (wetness > 0.08) {
        float wetFres = pow(1.0 - ndv, 4.2) * wetness;
        staticCol += skyAmb * wetFres * 1.15 * boulderAO;
    }

    float meniscus = lerp(0.42, 1.0, smoothstep(0.0, 0.09, dShore));

    o.rt0 = float4(staticCol * meniscus, 2.0); // a == 2.0 -> SHORELINE
    o.rt1 = float4(albedo * meniscus, rough);
    o.rt2 = float4(N.x, N.z, shadow * totalAO, shadow * boulderAO * meniscus);
    float4 clipP = mul(gViewProj, float4(hitPos, 1.0));
    o.depth = saturate(clipP.z / clipP.w);
    return o;
}

// -------------------------------------------------------------------------
// Analytic-Gradient 2D Value Noise (3x fewer hashes than finite-diff Noise2D!)
// -------------------------------------------------------------------------
float2 Noise2DGrad(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u  = f * f * (3.0 - 2.0 * f);
    float2 du = 6.0 * f * (1.0 - f);

    float a = Hash21(i);
    float b = Hash21(i + float2(1.0, 0.0));
    float c = Hash21(i + float2(0.0, 1.0));
    float d = Hash21(i + float2(1.0, 1.0));

    float gx = du.x * ((b - a) + (a - b - c + d) * u.y);
    float gy = du.y * ((c - a) + (a - b - c + d) * u.x);
    return float2(gx, gy);
}

float3 EvalLakeNormalFast(float2 xz, float distCam, float dShore) {
    float time = gEyePosTime.w;
    float breeze = gSettings.z;

    float amp = (0.006 + 0.024 * breeze) / (1.0 + distCam * 0.035);
    float2 windDir = float2(0.92468, 0.38075);
    float2 p1 = xz * float2(1.45, 3.80) - windDir * time * (0.45 + 0.95 * breeze);
    float2 p2 = xz * float2(3.10, 8.20) + float2(-0.55, 0.80) * time * (0.65 + 1.25 * breeze);
    float2 p3 = xz * float2(0.55, 1.40) - float2(0.40, 0.20) * time * 0.28;

    float2 g1 = Noise2DGrad(p1) * float2(1.45, 3.80) * 0.55;
    float2 g2 = Noise2DGrad(p2) * float2(3.10, 8.20) * 0.30;
    float2 g3 = Noise2DGrad(p3) * float2(0.55, 1.40) * 0.45;
    float2 grad = (g1 + g2 + g3) * amp;

    if (dShore > 0.0 && dShore < 2.2) {
        float lap = sin(dShore * 9.0 + time * (1.8 + 1.2 * breeze)) * exp(-dShore * 1.5);
        grad.y += lap * (0.018 + 0.015 * breeze);
    }

    [loop]
    for (int i = 0; i < 8; ++i) {
        float4 rip = gRipples[i];
        float age = time - rip.z;
        if (rip.w > 0.001 && age > 0.0 && age < 6.5) {
            float2 dVec = xz - rip.xy;
            float r = length(dVec);
            float waveRadius = age * 1.55;
            float ringDist = r - waveRadius;
            float packet = exp(-(ringDist * ringDist) / (0.28 + age * 0.16));
            float env = rip.w * exp(-age * 0.62) / (1.0 + r * 0.45);
            float phase = ringDist * 11.5 - age * 3.0;
            float slope = cos(phase) * packet * env * 0.14;
            grad += (dVec / max(r, 1e-4)) * slope;
        }
    }

    return normalize(float3(-grad.x, 1.0, -grad.y));
}

// -------------------------------------------------------------------------
// DYNAMIC PASS: Ultra-Fast 60 FPS Composite over Cached Static Backdrop!
// -------------------------------------------------------------------------
float4 PSBackdrop(FullscreenVSOut input) : SV_Target {
    int2 px = (int2)input.pos.xy;
    float4 rt0 = tCache0.Load(int3(px, 0));
    int mood = (int)round(gSettings.w);

    // ---------------------------------------------------------------------
    // CASE 1: SKY / MOUNTAINS / PINES (1 texture tap — ~50% of screen!)
    // ---------------------------------------------------------------------
    if (rt0.a <= 0.25) {
        float3 col = rt0.rgb;
        float skyUnocc = saturate(-rt0.a);
        if (skyUnocc > 0.001) {
            bool anyMeteor = (gMeteors[0].z > -10.0) || (gMeteors[1].z > -10.0) || (gMeteors[2].z > -10.0);
            if (mood == 2 || anyMeteor) {
                float3 dir = ReconstructWorldRay(input.uv);
                if (mood == 2)  col += EvalFaintAurora(dir) * skyUnocc;
                if (anyMeteor)  col += EvalMeteors(dir) * skyUnocc;
            }
        }
        return float4(col, 1.0);
    }

    float3 eye = gEyePosTime.xyz;
    float3 dir = ReconstructWorldRay(input.uv);

    // ---------------------------------------------------------------------
    // CASE 2: ANIMATED ALPINE LAKE (1 reflection LUT tap + dynamic lights!)
    // ---------------------------------------------------------------------
    if (rt0.a < 1.5) {
        float3 hitWater = float3(rt0.x, 0.0, rt0.y);
        float dEdge = rt0.z;
        float shoreAO = smoothstep(0.0, 0.65, dEdge);
        float distCam = length(hitWater - eye);

        float3 N = EvalLakeNormalFast(hitWater.xz, distCam, dEdge);
        float3 V = -dir;
        float3 R = reflect(dir, N);
        R.y = abs(R.y) + 0.002;
        R = normalize(R);

        // O(1) bilinear lookup from prebaked panoramic sky+mountain+pine+Moon LUT
        float rAz   = atan2(R.x, -R.z);
        float rElev = asin(clamp(R.y, 0.0, 1.0));
        float2 envUV = float2(saturate(rAz / 3.30 + 0.5), saturate(rElev / 0.85));
        float4 envTap = tReflEnv.SampleLevel(sLinear, envUV, 0);
        float3 reflSky = envTap.rgb;
        if (mood == 2 && envTap.a > 0.001) {
            reflSky += EvalFaintAurora(R) * envTap.a;
        }

        float ndv = saturate(dot(N, V));
        float fresnel = 0.04 + 0.88 * pow(1.0 - ndv, 4.2);

        float3 deepWater = (mood == 1) ? float3(0.004, 0.009, 0.020) : float3(0.002, 0.005, 0.012);
        float3 waterCol = lerp(deepWater, reflSky * 0.78, fresnel * (0.68 + 0.32 * shoreAO));

        // Dancing 3-lobe warm amber campfire reflection across rippled dark lake
        float fireInt = gSettings.x;
        float flicker = gFireState.w;
        float firePower = (0.25 + 1.48 * fireInt) * flicker;
        float3 fCol = FirelightColor();

        float3 fireRefl = float3(0.0, 0.0, 0.0);
        [unroll]
        for (int fl = 0; fl < 3; ++fl) {
            float fIdx = (float)fl;
            float lobeH = 0.55 + fIdx * 0.45 + 0.14 * sin(gEyePosTime.w * (5.5 + fIdx * 2.3) + fIdx * 2.0);
            float3 lightP = gFireState.xyz + float3(gFireJitter.x * (0.6 + 0.4 * fIdx) + (fIdx - 1.0) * 0.18,
                                                    lobeH,
                                                    gFireJitter.z * 0.5);
            float3 toL = lightP - hitWater;
            float lDist = length(toL);
            float3 L = toL / max(lDist, 1e-4);

            float align = saturate(dot(R, L));
            float sparkleSharp = pow(align, lerp(42.0, 12.0, gSettings.z));
            float broadGlow    = pow(align, 4.8) * 0.28;

            float distFade = 1.0 / (1.0 + lDist * lDist * 0.068 + lDist * 0.10);
            float3 lobeTint = lerp(float3(1.0, 0.36, 0.06), float3(1.0, 0.68, 0.20), fIdx * 0.4);
            fireRefl += lobeTint * (sparkleSharp * 3.1 + broadGlow) * distFade;
        }

        float dFireXZ = length(hitWater.xz - gFireState.xz);
        float nearFireWash = exp(-dFireXZ * 0.22) * (0.45 + 0.55 * saturate(dot(N, normalize(float3(gFireState.x - hitWater.x, 0.75, gFireState.z - hitWater.z)))));
        fireRefl += fCol * nearFireWash * 0.34;
        waterCol += fireRefl * firePower * (0.42 + 0.58 * fresnel) * (0.55 + 0.45 * shoreAO);

        // Dynamic slender shimmering silver moonlight column steered by draggable gMoonDir
        if (mood == 1 && gMoonDir.w > 0.5) {
            float3 moonDir = normalize(gMoonDir.xyz);
            float3 mRight  = normalize(cross(float3(0.0, 1.0, 0.0), moonDir));
            float3 mUp     = cross(moonDir, mRight);

            float3 nMoon = normalize(float3(N.x * 0.34, N.y, N.z * 1.45));
            float3 rMoon = reflect(dir, nMoon);
            rMoon.y = abs(rMoon.y) + 0.002;
            rMoon = normalize(rMoon);

            float forwardMask = step(0.0, dot(rMoon, moonDir));
            float dx = dot(rMoon, mRight);
            float dy = dot(rMoon, mUp);

            float breeze = gSettings.z;
            float sigXCore = lerp(0.014, 0.026, breeze);
            float sigYCore = lerp(0.115, 0.220, breeze);
            float sigXMid  = lerp(0.032, 0.056, breeze);
            float sigYMid  = lerp(0.180, 0.320, breeze);

            float waveDash = 0.28 + 0.72 * smoothstep(-0.012, 0.038, N.z);
            float coreColumn = exp(-(dx * dx) / (sigXCore * sigXCore) - (dy * dy) / (sigYCore * sigYCore))
                             * 1.25 * waveDash;
            float innerRibbon = exp(-(dx * dx) / (sigXMid * sigXMid) - (dy * dy) / (sigYMid * sigYMid))
                              * 0.22 * (0.50 + 0.50 * waveDash);

            waterCol += float3(0.76, 0.87, 1.00) * (coreColumn + innerRibbon) * forwardMask
                      * (0.45 + 0.55 * fresnel) * (0.40 + 0.60 * shoreAO);
        }

        // Soft darkened waterline edge meniscus
        float shoreBlend = 1.0 - smoothstep(0.0, 0.11, dEdge);
        waterCol *= lerp(1.0, 0.52, shoreBlend * 0.72);

        float farMist = smoothstep(32.0, 190.0, distCam);
        float3 horizonMistCol = (mood == 1) ? float3(0.018, 0.030, 0.054) : float3(0.008, 0.014, 0.028);
        waterCol = lerp(waterCol, horizonMistCol, farMist * 0.65);

        return float4(waterCol, 1.0);
    }

    // ---------------------------------------------------------------------
    // CASE 3: CACHED PBR SHORELINE + LIVE FLICKERING FIRELIGHT (3 taps!)
    // ---------------------------------------------------------------------
    float4 rt1 = tCache1.Load(int3(px, 0));
    float4 rt2 = tCache2.Load(int3(px, 0));
    float depth = tStaticDepth.Load(int3(px, 0));

    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    float4 wp = mul(gInvViewProj, float4(ndc, depth, 1.0));
    float3 pos = wp.xyz / max(wp.w, 1e-5);

    float3 col       = rt0.rgb;
    float3 albedoMen = rt1.rgb;
    float  rough     = rt1.a;
    float3 N         = float3(rt2.x, sqrt(saturate(1.0 - rt2.x * rt2.x - rt2.y * rt2.y)), rt2.y);
    float  shTotalAO = rt2.z;
    float  shBldMen  = rt2.w;

    float fireInt = gSettings.x;
    float flicker = gFireState.w;
    float firePower = (0.28 + 1.58 * fireInt) * flicker;
    float3 fCol = FirelightColor();

    float3 fireLightPos = gFireState.xyz + float3(0.0, 0.54, 0.0) + gFireJitter.xyz;
    float3 Lvec = fireLightPos - pos;
    float dist = length(Lvec);
    float3 L = Lvec / max(dist, 1e-4);
    float3 V = -dir;

    float ndl = saturate(dot(N, L) * 0.90 + 0.10);
    float atten = 1.0 / (0.85 + dist * dist * 0.54 + dist * 0.22);

    // Diffuse warm firelight with cached boulder shadow & micro-pebble crevice AO
    col += albedoMen * fCol * ndl * atten * shTotalAO * firePower * 3.8;

    // Physically inspired rough/wet specular firelight glints across river stones & wet shingle
    float3 H = normalize(L + V);
    float ndh = saturate(dot(N, H));
    float invR = saturate(1.0 - rough);
    float specPower = lerp(14.0, 220.0, pow(invR, 1.6));
    float fres = 0.04 + 0.96 * pow(1.0 - saturate(dot(H, V)), 5.0);
    float specGain = lerp(0.22, 2.15, pow(invR, 1.4));
    float spec = pow(ndh, specPower) * fres * specGain;
    col += fCol * spec * atten * shBldMen * firePower * 3.2;

    // Secondary warm ember bounce right beneath the inner boulder ring
    float rFire = length(pos.xz - gFireState.xz);
    float underGlow = exp(-rFire * rFire * 1.25) * firePower * shTotalAO;
    col += float3(1.0, 0.26, 0.03) * albedoMen * underGlow * 0.85;

    return float4(col, 1.0);
}

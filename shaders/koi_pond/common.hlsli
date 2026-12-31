// common.hlsli
// Shared constant buffers, quintic gradient noise (zero grid artifacts),
// optical Voronoi liquid caustics, crystal-clear Beer-Lambert underwater
// extinction, ACES filmic tone mapping, and IGN dithering.

cbuffer FrameCB : register(b0) {
    float4x4 g_vp;
    float4   g_resolutionTime; // xy = resolution, z = timeSec, w = aspect
    float4   g_pondInfo;       // xy = pondHalfXY, z = causticStrength, w = specStrength
    float4   g_eyePos;         // xyz = eye, w = activeKoiCount
    float4   g_lightDir;       // xyz = normalized light dir, w = floorStyle (0 = Sand, 1 = Dark Pebbles)
    float4   g_sunColor;       // rgb = sun/moon linear radiance
    float4   g_ambient;        // rgb = ambient fill
    float4   g_absorb;         // rgb = Beer-Lambert absorption coeff
    float4   g_scatter;        // rgb = deep underwater in-scatter color
    float4   g_skyZenith;      // rgb
    float4   g_skyHorizon;     // rgb
    float4   g_canopyDark;     // rgb
    float4   g_canopyLit;      // rgb
    float4   g_koiShadows[16]; // xy = pos, z = heading, w = scale
    float4   g_koiDepths[16];  // x = zDepth, y = active (1.0 or 0.0)
    float4   g_padShadows[12]; // xy = pos, z = radius (0 if inactive)
};

cbuffer ObjectCB : register(b1) {
    float4 g_objPosScale; // xyz = world pos, w = scale/radius
    float4 g_objMotion;   // x = heading/rot, y = swimPhase, z = turnBend, w = pitch
    float4 g_objExtra;    // x = patternType/hasLotus, y = seed/tintShift, z = tiltX, w = tiltY
    float4 g_baseColor;
    float4 g_patchColor;
    float4 g_accentColor;
    float4 g_finColor;
};

float hash21(float2 p) {
    p = frac(p * float2(127.1, 311.7));
    p += dot(p, p + 34.53);
    return frac(p.x * p.y);
}

float2 hash22(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float vnoise(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// Smooth 2D quintic gradient (Perlin) noise — eliminates axis-aligned square artifacts
float2 grad2(float2 cell) {
    float a = hash21(cell) * 6.2831853;
    return float2(cos(a), sin(a));
}

float gnoise(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float a = dot(grad2(i + float2(0.0, 0.0)), f - float2(0.0, 0.0));
    float b = dot(grad2(i + float2(1.0, 0.0)), f - float2(1.0, 0.0));
    float c = dot(grad2(i + float2(0.0, 1.0)), f - float2(0.0, 1.0));
    float d = dot(grad2(i + float2(1.0, 1.0)), f - float2(1.0, 1.0));
    return 0.5 + 0.5 * lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float fbm(float2 p) {
    float v = 0.0;
    float amp = 0.5;
    float2x2 rot = float2x2(1.62, 1.18, -1.18, 1.62);
    [unroll]
    for (int i = 0; i < 4; ++i) {
        v += amp * gnoise(p);
        p = mul(rot, p);
        amp *= 0.5;
    }
    return v;
}

// High-resolution 6-octave mineral FBM for razor-sharp wet stone & gravel detail
float rockFbm6(float2 p) {
    float v = 0.0;
    float amp = 0.5;
    float2x2 rot = float2x2(1.60, 1.20, -1.20, 1.60);
    [unroll]
    for (int i = 0; i < 6; ++i) {
        v += amp * gnoise(p);
        p = mul(rot, p);
        amp *= 0.52;
    }
    return v;
}

// Organic liquid optical caustics (domain-warped parabolic cellular focus webs)
float liquidCausticCell(float2 uv, float t) {
    float2 w = float2(
        sin(uv.y * 1.85 + t * 0.85) + 0.5 * cos(uv.x * 2.3 - t * 0.65),
        cos(uv.x * 1.75 - t * 0.78) + 0.5 * sin(uv.y * 2.1 + t * 0.72)
    );
    float2 p = uv + w * 0.28;
    float2 g = floor(p);
    float2 f = frac(p);
    float minDistSq = 2.25;
    [unroll]
    for (int iy = -1; iy <= 1; ++iy) {
        [unroll]
        for (int ix = -1; ix <= 1; ++ix) {
            float2 lat = float2((float)ix, (float)iy);
            float2 rnd = hash22(g + lat);
            float2 pt = lat + 0.5 + 0.40 * sin(t + 6.2831853 * rnd);
            float2 dv = pt - f;
            minDistSq = min(minDistSq, dot(dv, dv));
        }
    }
    return pow(saturate(sqrt(minDistSq) * 1.32), 3.2);
}

// Dual-layer chromatic optical caustics refracted by water wave gradients
float3 opticalCaustics(float2 worldXY, float t, float2 rGrad) {
    float2 baseUV = worldXY * 1.20 + rGrad * 0.68;
    float2 disp = float2(0.022, -0.016) + rGrad * 0.048;
    float r1 = liquidCausticCell(baseUV + disp, t * 0.92);
    float g1 = liquidCausticCell(baseUV,        t * 0.92);
    float b1 = liquidCausticCell(baseUV - disp, t * 0.92);

    float2x2 rot2 = float2x2(0.78, -0.62, 0.62, 0.78);
    float2 uv2 = mul(rot2, baseUV * 1.55) + float2(3.1, -2.4);
    float fine = liquidCausticCell(uv2, -t * 0.76);

    float3 c = float3(r1, g1, b1) * 0.92 + fine * 0.65;
    return pow(clamp(c, 0.0, 1.8), 1.18);
}

// Crystal-clear spring-fed pond Beer-Lambert spectral extinction (always 100% clear)
float3 applyUnderwaterAbsorption(float3 color, float depthMeters) {
    float d = max(0.0, depthMeters);
    float3 transmittance = exp(-d * g_absorb.rgb * 0.52);
    return color * transmittance + g_scatter.rgb * (1.0 - transmittance);
}

float3 acesFilm(float3 x) {
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

float ignDither(float2 pixelPos) {
    float3 magic = float3(0.06711056, 0.00583715, 52.9829189);
    return frac(magic.z * frac(dot(pixelPos, magic.xy))) - 0.5;
}

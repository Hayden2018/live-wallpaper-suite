// common.hlsli
// Shared constant buffers, seamless 3D procedural noise, ACES filmic tone
// mapping, and IGN dithering for the HDR Gravitational Black Hole pipeline.

cbuffer FrameCB : register(b0) {
    float4x4 g_invVp;
    float4   g_eyePosTime; // xyz = camera world pos, w = realTimeSec
    float4   g_camRight;   // xyz = camera right basis, w = aspect
    float4   g_camUp;      // xyz = camera up basis,    w = fovY
    float4   g_resParams;  // xy = target resolution, z = starDensity (0..1), w = glowIntensity (0..1)
    float4   g_simParams;  // x = diskPhaseSec, y = themeId (0=Gold,1=Quasar,2=Crimson), z = bloomStrength, w = camDist
};

cbuffer PostCB : register(b1) {
    float4   g_postParams; // xy = blurStepUV, z = tightBloomWeight, w = wideBloomWeight
};

static const float PI     = 3.14159265359;
static const float TWO_PI = 6.28318530718;

float hash31(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float3 hash33(float3 p) {
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.xxy + p.yxx) * p.zyx);
}

float noise3D(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * (3.0 - 2.0 * f);

    float n000 = hash31(i + float3(0, 0, 0));
    float n100 = hash31(i + float3(1, 0, 0));
    float n010 = hash31(i + float3(0, 1, 0));
    float n110 = hash31(i + float3(1, 1, 0));
    float n001 = hash31(i + float3(0, 0, 1));
    float n101 = hash31(i + float3(1, 0, 1));
    float n011 = hash31(i + float3(0, 1, 1));
    float n111 = hash31(i + float3(1, 1, 1));

    float nx00 = lerp(n000, n100, u.x);
    float nx10 = lerp(n010, n110, u.x);
    float nx01 = lerp(n001, n101, u.x);
    float nx11 = lerp(n011, n111, u.x);
    float nxy0 = lerp(nx00, nx10, u.y);
    float nxy1 = lerp(nx01, nx11, u.y);
    return lerp(nxy0, nxy1, u.z);
}

float fbm3D_2(float3 p) {
    float v = 0.5 * noise3D(p);
    p = p * 2.05 + float3(7.3, -5.1, 11.4);
    v += 0.25 * noise3D(p);
    return v;
}

float fbm3D_3(float3 p) {
    float v = 0.0;
    float amp = 0.5;
    [unroll]
    for (int i = 0; i < 3; ++i) {
        v += amp * noise3D(p);
        p = p * 2.05 + float3(7.3, -5.1, 11.4);
        amp *= 0.5;
    }
    return v;
}

float fbm3D_4(float3 p) {
    float v = 0.0;
    float amp = 0.5;
    [unroll]
    for (int i = 0; i < 4; ++i) {
        v += amp * noise3D(p);
        p = p * 2.04 + float3(13.7, -9.2, 7.1);
        amp *= 0.5;
    }
    return v;
}

float3 acesFilm(float3 x) {
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

float ignDither(float2 pixelPos) {
    float3 magic = float3(0.06711056, 0.00583715, 52.9829189);
    return frac(magic.z * frac(dot(pixelPos, magic.xy))) - 0.5;
}

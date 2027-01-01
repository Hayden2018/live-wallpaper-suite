// common.hlsli
// Shared constant buffer, 3D camera & panoramic ray helpers, noise functions,
// aurora palettes, and ACES/IGN post-processing for Aurora Borealis over a
// 3D Forested Nordic Alpine Valley & Winding Side Fjord.

static const float PI     = 3.14159265359;
static const float TWO_PI = 6.28318530718;

static const uint MAX_EXCITES = 4;

cbuffer FrameCB : register(b0) {
    float4 g_resTime;      // x=width, y=height, z=aspect, w=simTime (aurora clock)
    float4 g_frameInfo;    // x=realTime, y=focalLen, z=panBlend, w=taskbarFrac
    float4 g_camPos;       // xyz=3D camera overlook position, w=unused
    float4 g_camRight;     // xyz=camera right basis, w=unused
    float4 g_camUp;        // xyz=camera up basis, w=unused
    float4 g_camFwd;       // xyz=camera forward basis, w=unused
    float4 g_visualA;      // x=auroraIntensity, y=auroraSpeedMult, z=starDensity, w=valleyMist
    float4 g_visualB;      // x=paletteId (0=Emerald,1=Violet,2=Storm), y=bloomStrength, z=exposure, w=unused
    float4 g_blurParams;   // xy=blurStepUV, zw=unused
    // Active single-click sky excitations in 3D sky angular coords:
    // xy = (azimuth, elevation), z = ageSec, w = strength
    float4 g_exciteData[MAX_EXCITES];
};

float hash11(float p) {
    p = frac(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return frac(p);
}

float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float2 hash22(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float3 hash32(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yxz + 33.33);
    return frac((p3.xxy + p3.yzz) * p3.zyx);
}

float valueNoise2(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash12(i + float2(0.0, 0.0));
    float b = hash12(i + float2(1.0, 0.0));
    float c = hash12(i + float2(0.0, 1.0));
    float d = hash12(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

static const float2x2 ROT2 = float2x2(0.80, -0.60, 0.60, 0.80);

float fbm2(float2 p) {
    float sum = 0.0;
    float amp = 0.5;
    [unroll]
    for (int i = 0; i < 4; ++i) {
        sum += amp * valueNoise2(p);
        p = mul(ROT2, p) * 2.03 + float2(13.7, 7.1);
        amp *= 0.5;
    }
    return sum;
}

float fbm2_2(float2 p) {
    float sum = 0.50 * valueNoise2(p);
    p = mul(ROT2, p) * 2.04 + float2(13.7, 7.1);
    sum += 0.25 * valueNoise2(p);
    return sum * 1.333333;
}

float fbm2_3(float2 p) {
    float sum = 0.0;
    float amp = 0.5;
    [unroll]
    for (int i = 0; i < 3; ++i) {
        sum += amp * valueNoise2(p);
        p = mul(ROT2, p) * 2.03 + float2(13.7, 7.1);
        amp *= 0.5;
    }
    return sum;
}

float ridgedNoise2_2(float2 p) {
    float n0 = 1.0 - abs(valueNoise2(p) * 2.0 - 1.0);
    n0 = n0 * n0;
    p = mul(ROT2, p) * 2.12 + float2(9.2, 4.7);
    float n1 = 1.0 - abs(valueNoise2(p) * 2.0 - 1.0);
    n1 = n1 * n1 * saturate(n0 * 1.6);
    return n0 * 0.62 + n1 * 0.34;
}

float ridgedNoise2(float2 p) {
    float sum = 0.0;
    float amp = 0.55;
    float weight = 1.0;
    [unroll]
    for (int i = 0; i < 4; ++i) {
        float n = 1.0 - abs(valueNoise2(p) * 2.0 - 1.0);
        n = n * n * weight;
        weight = saturate(n * 1.6);
        sum += n * amp;
        p = mul(ROT2, p) * 2.12 + float2(9.2, 4.7);
        amp *= 0.48;
    }
    return sum;
}

float ridgedNoise2_5(float2 p) {
    float sum = 0.0;
    float amp = 0.54;
    float weight = 1.0;
    [unroll]
    for (int i = 0; i < 5; ++i) {
        float n = 1.0 - abs(valueNoise2(p) * 2.0 - 1.0);
        n = n * n * weight;
        weight = saturate(n * 1.65);
        sum += n * amp;
        p = mul(ROT2, p) * 2.08 + float2(7.3, 11.4);
        amp *= 0.48;
    }
    return sum;
}

// Compute 3D world-space camera ray with aspect-adaptive panoramic framing
// (rectilinear on 16:9 & 9:16; smooth cylindrical panorama on 32:9 ultrawide)
float3 ComputeCameraRay(float2 uv) {
    float aspect   = g_resTime.z;
    float focalLen = g_frameInfo.y;
    float panBlend = g_frameInfo.z;

    float px = (uv.x - 0.5) * 2.0 * aspect;
    float py = (0.5 - uv.y) * 2.0;

    float3 localRect = normalize(float3(px, py, focalLen));

    float panScale = max(focalLen * 1.75, 1.0);
    float yaw = px / panScale;
    float pitch = atan2(py, focalLen);
    float cp = cos(pitch);
    float3 localPan = float3(sin(yaw) * cp, sin(pitch), cos(yaw) * cp);

    float3 localDir = normalize(lerp(localRect, localPan, panBlend));
    return normalize(g_camRight.xyz * localDir.x + g_camUp.xyz * localDir.y + g_camFwd.xyz * localDir.z);
}

// Map a 3D upper-hemisphere direction (dir.y >= 0) to 512x256 sky envmap UV
// Azimuth 0 points forward along -Z
float2 DirToSkyEnvUV(float3 dir) {
    float az = atan2(dir.x, -dir.z); // [-PI, PI]
    float el = asin(saturate(dir.y)); // [0, PI/2]
    return float2(frac(az / TWO_PI + 0.5), clamp(1.0 - el / (PI * 0.5), 0.004, 0.996));
}

float3 SkyEnvUVToDir(float2 uv) {
    float az = (uv.x - 0.5) * TWO_PI;
    float el = (1.0 - uv.y) * (PI * 0.5);
    float ce = cos(el);
    return normalize(float3(sin(az) * ce, sin(el), -cos(az) * ce));
}

// Ambient aurora skylight tint for each palette
float3 GetPaletteAmbient(int paletteId) {
    if (paletteId == 1) {
        return float3(0.16, 0.13, 0.34); // Polar Violet
    } else if (paletteId == 2) {
        return float3(0.22, 0.24, 0.22); // Solar Storm
    }
    return float3(0.05, 0.24, 0.21);     // Nordic Emerald
}

// Physically inspired altitude emission gradient for aurora curtains
float3 GetAuroraPaletteColor(float alt, float exciteBoost, int paletteId) {
    float3 col;
    if (paletteId == 1) {
        // Polar Violet: icy aqua-mint base -> electric amethyst -> rose-magenta crown
        float3 cLow  = float3(0.14, 0.96, 0.88);
        float3 cMid  = float3(0.56, 0.22, 1.00);
        float3 cHigh = float3(0.90, 0.18, 0.64);
        float3 cTop  = float3(0.38, 0.06, 0.46);
        col = lerp(cLow, cMid, smoothstep(0.04, 0.32, alt));
        col = lerp(col, cHigh, smoothstep(0.30, 0.66, alt));
        col = lerp(col, cTop,  smoothstep(0.66, 1.00, alt));
        col = lerp(col, float3(0.38, 0.95, 1.00), saturate(exciteBoost * 0.38));
    } else if (paletteId == 2) {
        // Solar Storm: hot nitrogen crimson-magenta fringe -> vivid emerald -> cyan -> ruby crown
        float3 cFringe = float3(1.00, 0.14, 0.50);
        float3 cLow    = float3(0.14, 1.00, 0.44);
        float3 cMid    = float3(0.08, 0.78, 0.84);
        float3 cHigh   = float3(0.66, 0.14, 0.76);
        float3 cTop    = float3(0.94, 0.12, 0.28);
        col = lerp(cFringe, cLow, smoothstep(0.02, 0.13, alt));
        col = lerp(col, cMid,     smoothstep(0.22, 0.48, alt));
        col = lerp(col, cHigh,    smoothstep(0.46, 0.74, alt));
        col = lerp(col, cTop,     smoothstep(0.72, 0.98, alt));
        float3 stormFlash = lerp(float3(1.00, 0.22, 0.60), float3(0.22, 1.00, 0.74), smoothstep(0.05, 0.35, alt));
        col = lerp(col, stormFlash, saturate(exciteBoost * 0.45));
    } else {
        // Nordic Emerald (Default): electric emerald-green -> glacial teal -> ethereal arctic violet
        float3 cLow  = float3(0.06, 1.00, 0.46);
        float3 cMid  = float3(0.04, 0.82, 0.74);
        float3 cHigh = float3(0.34, 0.18, 0.86);
        float3 cTop  = float3(0.24, 0.07, 0.48);
        col = lerp(cLow, cMid, smoothstep(0.08, 0.38, alt));
        col = lerp(col, cHigh, smoothstep(0.38, 0.74, alt));
        col = lerp(col, cTop,  smoothstep(0.74, 1.00, alt));
        float3 exciteTint = lerp(float3(0.95, 0.24, 0.62), float3(0.18, 0.98, 0.90), smoothstep(0.05, 0.32, alt));
        col = lerp(col, exciteTint, saturate(exciteBoost * 0.38));
    }
    return col;
}

// ACES Filmic Tone Mapping (Narkowicz 2015)
float3 acesFilm(float3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

// Interleaved Gradient Noise (Jimenez 2014)
float ignDither(float2 pixelPos) {
    float3 magic = float3(0.06711056, 0.00583715, 52.9829189);
    return frac(magic.z * frac(dot(pixelPos, magic.xy))) - 0.5;
}

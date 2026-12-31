// shaders/fireworks/common.hlsli
// Shared constants, coordinate transforms, noise, SDF primitives, and tonemapping
// for New Year Fireworks (Sydney, Hong Kong, Paris).

cbuffer FrameCB : register(b0) {
    float4 uResTime;     // x=resW, y=resH, z=time, w=aspect
    float4 uViewInfo;    // x=horizonY, y=zoom, z=cityId (0=Sydney,1=HK,2=Paris), w=taskbarFrac
    float4 uSettings;    // x=fireworkIntensity, y=skylineGlow, z=starDensity, w=frameIdx
    float4 uPostParams;  // x=blurX, y=blurY, z=bloomIntensity, w=reflectionPass (0 or 1)
    float4 uFlashPos[8]; // x=worldX, y=worldY, z=intensity, w=radius
    float4 uFlashCol[8]; // x=r, y=g, z=b, w=unused
};

struct VSQuadOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

static const float PI = 3.14159265359;
static const float TWO_PI = 6.28318530718;

// Isotropic skyline/firework world space:
//   wy = 0.0 at waterline (cleanly above taskbar), wy > 0 sky, wy < 0 harbor water.
//   1 unit of wx == 1 unit of wy in pixels across 16:9, 32:9, and 9:16!
float2 ScreenUVToWorld(float2 uv) {
    float aspect   = max(0.25, uResTime.w);
    float horizonY = uViewInfo.x;
    float zoom     = uViewInfo.y;
    float skyH     = max(0.35, 1.0 - horizonY);
    float sy       = 1.0 - uv.y;
    float wy       = ((sy - horizonY) / skyH) * zoom;
    float wx       = ((uv.x - 0.5) * aspect / skyH) * zoom;
    return float2(wx, wy);
}

float2 WorldToScreenUV(float2 wp) {
    float aspect   = max(0.25, uResTime.w);
    float horizonY = uViewInfo.x;
    float zoom     = max(0.01, uViewInfo.y);
    float skyH     = max(0.35, 1.0 - horizonY);
    float u        = 0.5 + (wp.x * skyH) / (aspect * zoom);
    float sy       = horizonY + (wp.y * skyH) / zoom;
    return float2(u, 1.0 - sy);
}

float Hash11(float p) {
    p = frac(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return frac(p);
}

float Hash21(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float2 Hash22(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float ValueNoise(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = Hash21(i);
    float b = Hash21(i + float2(1.0, 0.0));
    float c = Hash21(i + float2(0.0, 1.0));
    float d = Hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float Fbm3(float2 p) {
    float v = 0.0;
    float a = 0.5;
    [unroll]
    for (int i = 0; i < 3; ++i) {
        v += a * ValueNoise(p);
        p = mul(float2x2(1.6, 1.2, -1.2, 1.6), p);
        a *= 0.5;
    }
    return v;
}

float SdBox(float2 p, float2 b) {
    float2 d = abs(p) - b;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0);
}

float SdSegment(float2 p, float2 a, float2 b) {
    float2 pa = p - a;
    float2 ba = b - a;
    float h = saturate(dot(pa, ba) / max(1e-6, dot(ba, ba)));
    return length(pa - ba * h);
}

float3 AcesFilm(float3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float InterleavedGradientNoise(float2 pix) {
    return frac(52.9829189 * frac(dot(pix, float2(0.06711056, 0.00583715))));
}

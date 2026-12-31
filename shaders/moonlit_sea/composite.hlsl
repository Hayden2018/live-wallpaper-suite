// composite.hlsl (Pass 3 — Filmic Post-Process & Dithering)
// Converts the linear RGBA16F scene buffer to 8-bit sRGB for display: applies a
// lightweight 4-tap highlight bloom, ACES Filmic tone mapping, aspect-safe
// vignette, and 1-LSB Interleaved Gradient Noise dithering to prevent sky banding.

#include "common.hlsli"

Texture2D<float4> tSceneHDR : register(t0);
SamplerState      sLinear   : register(s0);

// ACES Filmic Tone Mapping (Narkowicz fit)
float3 ACESFilm(float3 x) {
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

// Interleaved Gradient Noise — eliminates 8-bit dark-sky gradient banding completely
float InterleavedGradientNoise(float2 px) {
    float3 magic = float3(0.06711056, 0.00583715, 52.9829189);
    return frac(magic.z * frac(dot(px, magic.xy)));
}

// Pass 3 pixel entry point: samples HDR scene (with vertical V-flip) and tonemaps to swapchain.
float4 PSMain(VSOut inp) : SV_TARGET {
    float2 texUV = float2(inp.uv.x, 1.0 - inp.uv.y);
    float3 hdr = tSceneHDR.Sample(sLinear, texUV).rgb;

    // Gentle HDR highlight bloom around the full moon & sharpest water sparkles
    float2 texel = 2.0 / max(uResolution, float2(1.0, 1.0));
    float3 s1 = tSceneHDR.Sample(sLinear, texUV + float2( texel.x,  texel.y)).rgb;
    float3 s2 = tSceneHDR.Sample(sLinear, texUV + float2(-texel.x,  texel.y)).rgb;
    float3 s3 = tSceneHDR.Sample(sLinear, texUV + float2( texel.x, -texel.y)).rgb;
    float3 s4 = tSceneHDR.Sample(sLinear, texUV + float2(-texel.x, -texel.y)).rgb;
    float3 bloom = max(s1 - 0.90, 0.0) + max(s2 - 0.90, 0.0) + max(s3 - 0.90, 0.0) + max(s4 - 0.90, 0.0);
    hdr += bloom * 0.075;

    // Cinema night exposure & ACES filmic curve
    hdr *= 1.05;
    float3 col = ACESFilm(hdr);

    // Subtle aspect-safe cinematic vignette
    float2 vigUV = (inp.uv - 0.5) * float2(1.10, 1.30);
    float vig = 1.0 - dot(vigUV, vigUV) * 0.18;
    col *= saturate(vig);

    // Linear -> sRGB
    col = pow(saturate(col), 1.0 / 2.2);

    // 1-LSB dithering for completely band-free dark midnight sky
    float dither = (InterleavedGradientNoise(inp.pos.xy) - 0.5) / 255.0;
    col = saturate(col + dither);

    if (uDebugBorder > 0.5) {
        float2 px = inp.pos.xy;
        float edgeDist = min(min(px.x, uResolution.x - 1.0 - px.x),
                             min(px.y, uResolution.y - 1.0 - px.y));
        if (edgeDist < 2.0) {
            col = float3(0.25, 0.80, 0.95);
        }
    }

    return float4(col, 1.0);
}

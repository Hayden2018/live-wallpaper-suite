// composite.hlsl (Pass 5 — HDR Glow Bloom, ACES Filmic Tonemap & IGN Dithering)
// Converts the linear RGBA16F rainy-window scene into display-ready sRGB:
//   - Gentle 8-tap HDR highlight bloom on neon bokeh & raindrop specular glints
//   - ACES Filmic tone mapping calibrated for dark desktop-icon legibility
//   - Subtle aspect-safe vignette
//   - 1-LSB Interleaved Gradient Noise dithering for band-free midnight gradients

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

float4 PSMain(VSOut inp) : SV_TARGET {
    float2 texUV = UvToTex(inp.uv);
    float3 hdr = tSceneHDR.Sample(sLinear, texUV).rgb;

    // Gentle dual-ring HDR glow around bright neon bokeh & glistening raindrop highlights
    float2 texel = 1.0 / max(uResolution, float2(1.0, 1.0));
    float3 bloom = float3(0.0, 0.0, 0.0);

    static const float2 ring1[4] = {
        float2( 1.5,  1.5), float2(-1.5,  1.5), float2( 1.5, -1.5), float2(-1.5, -1.5)
    };
    static const float2 ring2[4] = {
        float2( 4.0,  0.0), float2(-4.0,  0.0), float2( 0.0,  4.0), float2( 0.0, -4.0)
    };

    [unroll]
    for (int i = 0; i < 4; ++i) {
        float3 s1 = tSceneHDR.Sample(sLinear, clamp(texUV + ring1[i] * texel, 0.001, 0.999)).rgb;
        float3 s2 = tSceneHDR.Sample(sLinear, clamp(texUV + ring2[i] * texel, 0.001, 0.999)).rgb;
        bloom += max(s1 - 0.68, 0.0) * 0.085 + max(s2 - 0.78, 0.0) * 0.065;
    }

    hdr += bloom;

    // Moody cinema night exposure (keeps desktop icons super readable across all moods)
    hdr *= 1.02;
    float3 col = ACESFilm(hdr);

    // Subtle aspect-safe vignette
    float2 vigUV = (inp.uv - 0.5) * float2(1.08, 1.24);
    float vig = 1.0 - dot(vigUV, vigUV) * 0.22;
    col *= saturate(vig);

    // Linear -> sRGB
    col = pow(saturate(col), 1.0 / 2.2);

    // 1-LSB IGN dithering for silky band-free dark midnight sky
    float dither = (InterleavedGradientNoise(inp.pos.xy) - 0.5) / 255.0;
    col = saturate(col + dither);

    if (uDebugBorder > 0.5) {
        float2 px = inp.pos.xy;
        float edgeDist = min(min(px.x, uResolution.x - 1.0 - px.x),
                             min(px.y, uResolution.y - 1.0 - px.y));
        if (edgeDist < 2.0) {
            col = float3(0.25, 0.85, 1.0);
        }
    }

    return float4(col, 1.0);
}

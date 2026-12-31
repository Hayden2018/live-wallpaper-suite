// mist_blur.hlsl (Pass 3 — Frosted Glass Condensation Diffusion Blur)
// Wide 13-tap aspect-safe Kawase/Gaussian diffusion pass applied to tCityBokeh
// so light seen through frosted condensation scatters smoothly across the glass,
// creating dramatic physical contrast against wiped streaks & raindrop trails.

#include "common.hlsli"

Texture2D<float4> tSource : register(t0);
SamplerState      sLinear : register(s0);

float4 PSMain(VSOut inp) : SV_TARGET {
    float2 texUV = UvToTex(inp.uv);
    float2 texel = (1.0 / max(uResolution, float2(1.0, 1.0))) * max(uBlurRadius, 1.0);

    // Weighted 13-tap circular diffusion kernel (zero box/cross artifacts)
    float3 c = tSource.SampleLevel(sLinear, texUV, 0).rgb * 0.18;

    static const float2 dirs[12] = {
        float2( 1.000,  0.000), float2( 0.500,  0.866), float2(-0.500,  0.866),
        float2(-1.000,  0.000), float2(-0.500, -0.866), float2( 0.500, -0.866),
        float2( 1.732,  1.000), float2( 0.000,  2.000), float2(-1.732,  1.000),
        float2(-1.732, -1.000), float2( 0.000, -2.000), float2( 1.732, -1.000)
    };
    static const float weights[12] = {
        0.085, 0.085, 0.085, 0.085, 0.085, 0.085,
        0.051666, 0.051666, 0.051666, 0.051666, 0.051666, 0.051666
    };

    [unroll]
    for (int i = 0; i < 12; ++i) {
        float2 sUV = clamp(texUV + dirs[i] * texel, 0.002, 0.998);
        c += tSource.SampleLevel(sLinear, sUV, 0).rgb * weights[i];
    }

    return float4(c, 1.0);
}

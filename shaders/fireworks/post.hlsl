// shaders/fireworks/post.hlsl
// Half-res soft-knee HDR bright pass, separable Gaussian bloom, and final
// ACES Filmic tonemapping + vignette + IGN dithering composite.

#include "common.hlsli"

Texture2D<float4> tScene : register(t0);
Texture2D<float4> tBloom : register(t1);
SamplerState sLinear : register(s0);

float4 PSBrightPass(VSQuadOut inp) : SV_TARGET {
    float3 c = tScene.Sample(sLinear, inp.uv).rgb;
    float lum = dot(c, float3(0.2126, 0.7152, 0.0722));
    float knee = 0.45;
    float thresh = 0.72;
    float soft = clamp(lum - thresh + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / max(1e-4, 4.0 * knee);
    float contrib = max(soft, lum - thresh) / max(lum, 1e-4);
    // Keep bloom vivid and well-controlled so dark night sky stays crisp
    float3 bright = c * saturate(contrib);
    return float4(min(bright, 6.0), 1.0);
}

float4 PSBlur(VSQuadOut inp) : SV_TARGET {
    float2 dir = uPostParams.xy;
    static const float w[5] = { 0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216 };
    float3 acc = tScene.Sample(sLinear, inp.uv).rgb * w[0];
    [unroll]
    for (int i = 1; i < 5; ++i) {
        float2 off = dir * float(i);
        acc += tScene.Sample(sLinear, inp.uv + off).rgb * w[i];
        acc += tScene.Sample(sLinear, inp.uv - off).rgb * w[i];
    }
    return float4(acc, 1.0);
}

float4 PSComposite(VSQuadOut inp) : SV_TARGET {
    float3 hdr = tScene.Sample(sLinear, inp.uv).rgb;
    float3 bloom = tBloom.Sample(sLinear, inp.uv).rgb;

    float3 col = hdr + bloom * uPostParams.z;

    // Gentle cinematic vignette keeping corners calm and velvety
    float2 v = inp.uv * 2.0 - 1.0;
    float vig = 1.0 - dot(v * float2(0.55, 0.65), v * float2(0.55, 0.65)) * 0.24;
    col *= saturate(vig);

    // ACES Filmic tonemapping + sRGB gamma
    col = AcesFilm(col * 1.06);
    col = pow(max(col, 0.0), 1.0 / 2.2);

    // Subtle IGN dithering eliminates 8-bit dark-sky banding
    float dither = (InterleavedGradientNoise(inp.pos.xy + uSettings.w * 0.37) - 0.5) / 255.0;
    col = saturate(col + dither);
    return float4(col, 1.0);
}

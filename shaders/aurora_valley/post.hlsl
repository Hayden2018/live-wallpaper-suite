// post.hlsl
// HDR Bloom extraction, wide separable 9-tap Gaussian bloom blur, and final
// ACES filmic composite + subtle framing vignette + IGN dithering to BackBuffer.

#include "common.hlsli"

Texture2D    g_tex0       : register(t0);
Texture2D    g_tex1       : register(t1);
SamplerState g_sampLinear : register(s0);

struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID) {
    VSOut o;
    float2 p = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    o.pos = float4(p, 0.0, 1.0);
    o.uv  = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return o;
}

// Pass A: Soft-knee HDR bright-pass extraction (glowing aurora ribbons + bright glints)
float4 PSBrightPass(VSOut inp) : SV_TARGET {
    float3 c = g_tex0.Sample(g_sampLinear, inp.uv).rgb;
    float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    float knee = smoothstep(0.32, 1.35, luma);
    return float4(c * knee * 0.72, 1.0);
}

// Pass B & C: Wide separable 9-tap Gaussian bloom blur
float4 PSBlur(VSOut inp) : SV_TARGET {
    float2 stepUV = g_blurParams.xy;
    static const float w0 = 0.204164;
    static const float w1 = 0.180174;
    static const float w2 = 0.123832;
    static const float w3 = 0.066282;
    static const float w4 = 0.027631;

    float3 sum = g_tex0.Sample(g_sampLinear, inp.uv).rgb * w0;
    sum += (g_tex0.Sample(g_sampLinear, inp.uv + stepUV * 1.0).rgb +
            g_tex0.Sample(g_sampLinear, inp.uv - stepUV * 1.0).rgb) * w1;
    sum += (g_tex0.Sample(g_sampLinear, inp.uv + stepUV * 2.0).rgb +
            g_tex0.Sample(g_sampLinear, inp.uv - stepUV * 2.0).rgb) * w2;
    sum += (g_tex0.Sample(g_sampLinear, inp.uv + stepUV * 3.0).rgb +
            g_tex0.Sample(g_sampLinear, inp.uv - stepUV * 3.0).rgb) * w3;
    sum += (g_tex0.Sample(g_sampLinear, inp.uv + stepUV * 4.0).rgb +
            g_tex0.Sample(g_sampLinear, inp.uv - stepUV * 4.0).rgb) * w4;
    return float4(sum, 1.0);
}

// Pass D: Final HDR + Bloom -> ACES Filmic -> IGN Dithered sRGB BackBuffer
float4 PSComposite(VSOut inp) : SV_TARGET {
    float3 hdr   = g_tex0.Sample(g_sampLinear, inp.uv).rgb;
    float3 bloom = g_tex1.Sample(g_sampLinear, inp.uv).rgb;

    float3 col = (hdr + bloom * g_visualB.y) * g_visualB.z;

    // Gentle arctic corner vignette (keeps screen edges calm and desktop icons crisp)
    float2 d = inp.uv - 0.5;
    float vig = 1.0 - 0.22 * dot(d, d);
    col = acesFilm(col * vig);

    // Gamma encode linear HDR -> sRGB + IGN dithering (zero 8-bit sky/mist banding)
    col = pow(max(col, 0.0), 1.0 / 2.2);
    col = saturate(col + ignDither(inp.pos.xy) / 255.0);
    return float4(col, 1.0);
}

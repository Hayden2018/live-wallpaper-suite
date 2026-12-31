// post.hlsl
// Dual-scale HDR Bloom (tight half-res + wide silky quarter-res separable 9-tap
// Gaussian blur), ACES filmic tone mapping, subtle deep-space vignette, and
// IGN dithering (zero 8-bit banding in dark space).

#include "common.hlsli"

Texture2D    g_tex0       : register(t0);
Texture2D    g_tex1       : register(t1);
Texture2D    g_tex2       : register(t2);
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

// Pass A: Soft-knee HDR bright-pass extraction (blinding inner plasma ring + photon ring)
float4 PSBrightPass(VSOut inp) : SV_TARGET {
    float3 c = g_tex0.Sample(g_sampLinear, inp.uv).rgb;
    // Clamp extreme single-pixel fireflies to keep bloom silky smooth
    c = min(c, 9.0);
    float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    float knee = smoothstep(0.72, 2.05, luma);
    return float4(c * knee * 0.70, 1.0);
}

// Pass B: Box 4-tap downsample (half-res -> quarter-res wide halo)
float4 PSDownsample(VSOut inp) : SV_TARGET {
    float2 d = g_postParams.xy;
    float3 c = 0.25 * (
        g_tex0.Sample(g_sampLinear, inp.uv + float2(-d.x, -d.y)).rgb +
        g_tex0.Sample(g_sampLinear, inp.uv + float2( d.x, -d.y)).rgb +
        g_tex0.Sample(g_sampLinear, inp.uv + float2(-d.x,  d.y)).rgb +
        g_tex0.Sample(g_sampLinear, inp.uv + float2( d.x,  d.y)).rgb);
    return float4(c, 1.0);
}

// Pass C: Wide separable 9-tap Gaussian bloom blur
float4 PSBlur(VSOut inp) : SV_TARGET {
    float2 stepUV = g_postParams.xy;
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

// Pass D: Final HDR + Dual-Scale Bloom -> ACES Filmic -> IGN Dithered sRGB BackBuffer
float4 PSComposite(VSOut inp) : SV_TARGET {
    float3 hdr        = g_tex0.Sample(g_sampLinear, inp.uv).rgb;
    float3 bloomTight = g_tex1.Sample(g_sampLinear, inp.uv).rgb;
    float3 bloomWide  = g_tex2.Sample(g_sampLinear, inp.uv).rgb;

    float bloomMaster = g_simParams.z;
    float3 col = hdr
               + bloomTight * (g_postParams.z * bloomMaster)
               + bloomWide  * (g_postParams.w * bloomMaster);

    // Subtle deep-space frame vignette (enhances edge icon contrast & focus)
    float2 d = inp.uv - 0.5;
    float vig = 1.0 - 0.24 * dot(d, d);
    col = acesFilm(col * vig);

    // Gamma encode linear HDR -> sRGB + IGN dithering (zero 8-bit banding!)
    col = pow(max(col, 0.0), 1.0 / 2.2);
    col = saturate(col + ignDither(inp.pos.xy) / 255.0);
    return float4(col, 1.0);
}

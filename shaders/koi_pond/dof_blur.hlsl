// dof_blur.hlsl
// Fast separable 9-tap optical Depth-of-Field Gaussian blur applied strictly to
// the deeper riverbed pass so swimming koi, ripples, and lily pads remain razor-sharp
// while the background floor softens into calm photographic bokeh.

#include "common.hlsli"

Texture2D    g_srcTex     : register(t0);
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

float4 PSMain(VSOut inp) : SV_TARGET {
    // g_objPosScale.xy = blur direction in UV units per tap (scaled cleanly to resolution)
    float2 stepUV = g_objPosScale.xy;

    // Smooth optical Gaussian weights (sigma ~ 2.1 taps, normalized to 1.0)
    static const float w0 = 0.204164;
    static const float w1 = 0.180174;
    static const float w2 = 0.123832;
    static const float w3 = 0.066282;
    static const float w4 = 0.027631;

    float3 sum = g_srcTex.Sample(g_sampLinear, inp.uv).rgb * w0;
    sum += (g_srcTex.Sample(g_sampLinear, inp.uv + stepUV * 1.0).rgb +
            g_srcTex.Sample(g_sampLinear, inp.uv - stepUV * 1.0).rgb) * w1;
    sum += (g_srcTex.Sample(g_sampLinear, inp.uv + stepUV * 2.0).rgb +
            g_srcTex.Sample(g_sampLinear, inp.uv - stepUV * 2.0).rgb) * w2;
    sum += (g_srcTex.Sample(g_sampLinear, inp.uv + stepUV * 3.0).rgb +
            g_srcTex.Sample(g_sampLinear, inp.uv - stepUV * 3.0).rgb) * w3;
    sum += (g_srcTex.Sample(g_sampLinear, inp.uv + stepUV * 4.0).rgb +
            g_srcTex.Sample(g_sampLinear, inp.uv - stepUV * 4.0).rgb) * w4;

    return float4(sum, 1.0);
}

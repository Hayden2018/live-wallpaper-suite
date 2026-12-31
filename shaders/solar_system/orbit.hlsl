// orbit.hlsl
// Renders delicate, crisp translucent orbital path lines around the Sun (and
// Moon's orbit around Earth) with a subtle trailing luminous wake right behind
// each planet's current orbital angle.

#include "common.hlsli"

struct VSIn {
    float3 pos : POSITION; // unit circle on XZ plane: (cos(a), 0, sin(a))
    float2 uv  : TEXCOORD0; // x = angle [0..2pi], y = unused
};

struct PSIn {
    float4 svPos : SV_POSITION;
    float  angle : TEXCOORD0;
};

PSIn VSMain(VSIn inp) {
    PSIn o;
    float4 wPos = mul(g_model, float4(inp.pos, 1.0));
    o.svPos = mul(g_vp, wPos);
    o.angle = inp.uv.x;
    return o;
}

float4 PSMain(PSIn inp) : SV_TARGET {
    float planetAng = g_extraA.w;
    // Signed angular distance trailing behind the planet [0 .. 2pi]
    float diff = frac((planetAng - inp.angle) / 6.2831853);
    // Brightest delicate head right behind the planet, tapering smoothly along its wake
    float wake = pow(saturate(1.0 - diff), 2.8);
    float baseAlpha = g_extraB.y;
    float alpha = baseAlpha * (0.28 + 0.72 * wake);

    float3 col = g_extraA.rgb * (0.65 + 0.95 * wake);
    return float4(col, alpha);
}

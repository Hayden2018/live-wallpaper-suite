// sun.hlsl
// Renders:
//   - VSSun / PSSun: High-dynamic-range boiling solar photosphere with animated
//     3D convective plasma granulation, active bright plages, dark sunspots, and
//     incandescent limb darkening (outputs HDR > 3.0 to drive silky corona bloom!).
//   - VSCorona / PSCorona: Camera-facing volumetric HDR solar corona halo with
//     subtle animated radial plasma streamers.

#include "common.hlsli"

// ===========================================================================
// 1. 3D Solar Photosphere
// ===========================================================================
struct VSSunIn {
    float3 pos  : POSITION;
    float3 norm : NORMAL;
};

struct PSSunIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 norm  : TEXCOORD1;
    float3 local : TEXCOORD2;
};

PSSunIn VSSun(VSSunIn inp) {
    PSSunIn o;
    float4 wPos = mul(g_model, float4(inp.pos, 1.0));
    o.world = wPos.xyz;
    o.norm  = normalize(mul((float3x3)g_model, inp.norm));
    o.local = normalize(inp.pos);
    o.svPos = mul(g_vp, wPos);
    return o;
}

float4 PSSun(PSSunIn inp) : SV_TARGET {
    float3 N = normalize(inp.norm);
    float3 V = normalize(g_eyePosTime.xyz - inp.world);
    float ndv = saturate(dot(N, V));

    float t = g_eyePosTime.w * 0.14;
    float3 p = normalize(inp.local);

    // Animated 3D turbulent solar plasma convection cells (domain-warped FBM)
    float3 warp = float3(
        fbm3D_3(p * 3.8 + float3(t, -t * 0.6, t * 0.4)),
        fbm3D_3(p * 3.8 + float3(-t * 0.7, t * 0.9, -t * 0.5) + 4.3),
        fbm3D_3(p * 3.8 + float3(t * 0.5, t * 0.4, -t * 0.8) + 8.7)
    );
    float gran = fbm3D(p * 6.8 + warp * 1.45 + float3(t * 0.4, 0.0, -t * 0.3));
    float fine = noise3D(p * 24.0 + warp * 2.2 - float3(0.0, t * 0.8, 0.0));
    float spotField = fbm3D_3(p * 2.6 + float3(1.2, -2.5, 3.1));

    // Incandescent temperature gradient from dark orange convective lanes to blinding white-gold hot plages
    float heat = saturate(gran * 0.78 + fine * 0.28);
    // Occasional darker cooler sunspot umbrae
    float sunspot = smoothstep(0.76, 0.86, spotField);
    heat = saturate(heat - sunspot * 0.48);

    float3 colCool  = float3(1.12, 0.20, 0.02);
    float3 colMid   = float3(2.25, 0.84, 0.09);
    float3 colHot   = float3(3.55, 2.20, 0.70);
    float3 colPlage = float3(4.90, 3.85, 2.15);

    float3 surf = lerp(colCool, colMid, smoothstep(0.18, 0.50, heat));
    surf = lerp(surf, colHot, smoothstep(0.48, 0.78, heat));
    surf = lerp(surf, colPlage, smoothstep(0.78, 0.96, heat));

    // Physical Eddington solar limb darkening + incandescent golden chromosphere rim
    float limbDark = pow(ndv, 0.48);
    float chromoRim = pow(1.0 - ndv, 3.5);
    float3 finalCol = surf * (0.42 + 0.68 * limbDark) + float3(3.2, 1.05, 0.16) * chromoRim * 0.82;

    return float4(finalCol, 1.0);
}

// ===========================================================================
// 2. Camera-Facing Volumetric HDR Solar Corona Billboard
// ===========================================================================
struct PSCoronaIn {
    float4 svPos : SV_POSITION;
    float2 uv    : TEXCOORD0; // -1 .. +1
};

PSCoronaIn VSCorona(uint vid : SV_VertexID) {
    static const float2 corners[6] = {
        float2(-1, -1), float2( 1, -1), float2( 1,  1),
        float2(-1, -1), float2( 1,  1), float2(-1,  1)
    };
    float2 c = corners[vid];
    float size = g_simParams.z * 3.85; // 3.85x Sun radius for lush soft volumetric corona
    float3 wPos = g_camRight.xyz * (c.x * size) + g_camUp.xyz * (c.y * size);
    PSCoronaIn o;
    o.svPos = mul(g_vp, float4(wPos, 1.0));
    o.uv = c;
    return o;
}

float4 PSCorona(PSCoronaIn inp) : SV_TARGET {
    float r = length(inp.uv);
    if (r >= 1.0) discard;

    float ang = atan2(inp.uv.y, inp.uv.x);
    float t = g_eyePosTime.w * 0.18;

    // Gentle radial coronal streamers rotating very slowly
    float ray1 = 0.5 + 0.5 * sin(ang * 7.0 + t * 0.9 + sin(ang * 3.0 - t * 0.5));
    float ray2 = 0.5 + 0.5 * cos(ang * 13.0 - t * 0.7);
    float streamers = 0.78 + 0.22 * (ray1 * 0.65 + ray2 * 0.35);

    // Smooth radial falloff fading strictly to 0.0 at billboard edge r = 1.0
    float edgeFade = pow(saturate(1.0 - r), 2.0);
    float innerGlow = exp(-r * 5.2) * 1.65;
    float outerHalo = exp(-r * 2.5) * 0.42 * streamers;
    float intensity = (innerGlow + outerHalo) * edgeFade;

    float3 col = lerp(float3(1.85, 0.72, 0.18), float3(2.8, 2.05, 1.05), exp(-r * 3.8));
    return float4(col * intensity, 1.0);
}

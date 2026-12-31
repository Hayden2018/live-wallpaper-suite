// water.hlsl
// Renders the pond water plane (Z = 0) with screen-space chromatic refraction
// of the RGBA16F underwater scene, dual-scale capillary + 2D wave-equation
// ripples, Schlick IOR 1.333 Fresnel dappled garden canopy reflection, specular
// sun/moon glints, ACES filmic tone mapping, and IGN dithering.

#include "common.hlsli"

Texture2D    g_underwaterTex : register(t0);
Texture2D    g_rippleTex     : register(t1);
SamplerState g_sampLinear    : register(s0);

struct VSIn {
    float3 pos : POSITION;
};

struct PSIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
};

PSIn VSMain(VSIn inp) {
    PSIn o;
    o.world = inp.pos;
    o.svPos = mul(g_vp, float4(inp.pos, 1.0));
    return o;
}

float4 PSMain(PSIn inp) : SV_TARGET {
    float2 screenUV = inp.svPos.xy / g_resolutionTime.xy;
    float2 rUV = (inp.world.xy / g_pondInfo.xy) * 0.5 + 0.5;
    float2 rGrad = g_rippleTex.Sample(g_sampLinear, saturate(rUV)).gb;

    float t = g_resolutionTime.z * 0.62;
    float2 wp = inp.world.xy;
    float2 cap1 = float2(
        cos(wp.x * 3.1 + wp.y * 1.4 + t * 1.6) * 0.011 + sin(wp.x * 1.8 - wp.y * 3.5 - t * 1.2) * 0.009,
        sin(wp.x * 2.2 - wp.y * 3.3 + t * 1.3) * 0.011 + cos(wp.x * 3.7 + wp.y * 1.9 - t * 1.5) * 0.008
    );
    float eps = 0.09;
    float fn0 = fbm(wp * 2.2 + float2(t * 0.25, -t * 0.18));
    float fnx = fbm((wp + float2(eps, 0.0)) * 2.2 + float2(t * 0.25, -t * 0.18));
    float fny = fbm((wp + float2(0.0, eps)) * 2.2 + float2(t * 0.25, -t * 0.18));
    float2 cap2 = float2(fn0 - fnx, fn0 - fny) * 0.14;

    float2 totalGrad = rGrad * 0.48 + cap1 + cap2;
    float3 N = normalize(float3(-totalGrad.x, -totalGrad.y, 1.0));
    float3 V = normalize(g_eyePos.xyz - inp.world);

    // Screen-space refraction (D3D11 UV origin matches SV_Position top-left!)
    float2 refractOffset = float2(totalGrad.x, -totalGrad.y) * 0.044;
    float2 uvR = clamp(screenUV + refractOffset * 1.05, 0.002, 0.998);
    float2 uvG = clamp(screenUV + refractOffset,        0.002, 0.998);
    float2 uvB = clamp(screenUV + refractOffset * 0.95, 0.002, 0.998);
    float3 refracted = float3(
        g_underwaterTex.Sample(g_sampLinear, uvR).r,
        g_underwaterTex.Sample(g_sampLinear, uvG).g,
        g_underwaterTex.Sample(g_sampLinear, uvB).b
    );

    // Contact shadow & surface-tension meniscus directly beneath floating lily pads
    float padAO = 1.0;
    [unroll]
    for (int i = 0; i < 12; ++i) {
        float rad = g_padShadows[i].z;
        if (rad > 0.01) {
            float d = length(inp.world.xy - g_padShadows[i].xy) / rad;
            padAO = min(padAO, lerp(0.46, 1.0, smoothstep(0.86, 1.15, d)));
        }
    }
    refracted *= padAO;

    // Physically grounded Schlick Fresnel (air->water IOR 1.333 => F0 = 0.02)
    float3 R = reflect(-V, N);
    float ndv = max(0.0, dot(N, V));
    float fresnel = 0.022 + 0.58 * pow(saturate(1.0 - ndv), 4.6);

    float skyT = saturate(R.z * 0.85 + 0.15);
    float3 skyCol = lerp(g_skyHorizon.rgb, g_skyZenith.rgb, skyT);
    float2 canopyUV = R.xy / max(0.28, R.z + 0.25) * 1.8 + float2(g_resolutionTime.z * 0.018, -g_resolutionTime.z * 0.012);
    float foliage1 = fbm(canopyUV);
    float foliage2 = vnoise(canopyUV * 5.5);
    float leafMask = smoothstep(0.42, 0.64, foliage1 + (foliage2 - 0.5) * 0.22);
    float branchEdge = smoothstep(0.25, 0.95, length(R.xy));
    float3 canopyCol = lerp(g_canopyDark.rgb, g_canopyLit.rgb, smoothstep(0.35, 0.78, foliage2));
    float3 envCol = lerp(skyCol, canopyCol, leafMask * (0.42 + 0.45 * branchEdge));

    float3 H = normalize(g_lightDir.xyz + V);
    float ndh = max(0.0, dot(N, H));
    float waveFacet = saturate(length(rGrad) * 1.55 + length(cap1 + cap2) * 8.0);
    float glint = pow(ndh, 320.0) * (0.55 + 1.65 * waveFacet);
    float sheen = pow(ndh, 48.0) * 0.065;
    float rippleRim = clamp(length(rGrad) * 0.15, 0.0, 0.15);

    float3 col = lerp(refracted, envCol, fresnel)
               + g_sunColor.rgb * (glint + sheen) * g_pondInfo.w
               + lerp(g_skyHorizon.rgb, g_sunColor.rgb, 0.4) * rippleRim * (0.28 + 0.72 * fresnel);

    float frameVig = 1.0 - 0.15 * dot(screenUV - 0.5, screenUV - 0.5);
    col = acesFilm(col * frameVig);
    col = saturate(col + ignDither(inp.svPos.xy) / 255.0);

    return float4(col, 1.0);
}

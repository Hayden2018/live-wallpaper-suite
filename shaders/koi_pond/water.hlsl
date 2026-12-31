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

// Fast smooth value noise with exact analytic derivatives (zero trig calls!)
float3 vnoiseGrad(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u  = f * f * (3.0 - 2.0 * f);
    float2 du = 6.0 * f * (1.0 - f);
    float a = hash21(i);
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));
    float k1 = b - a;
    float k2 = c - a;
    float k3 = a - b - c + d;
    float val = a + k1 * u.x + k2 * u.y + k3 * u.x * u.y;
    float2 grad = du * float2(k1 + k3 * u.y, k2 + k3 * u.x);
    return float3(val, grad);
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

    // 2-octave analytic-gradient capillary wavelets (replaces 3x 4-octave fbm finite diffs)
    float2 capUV = wp * 2.2 + float2(t * 0.25, -t * 0.18);
    float2x2 rot2 = float2x2(1.62, 1.18, -1.18, 1.62);
    float3 n0 = vnoiseGrad(capUV);
    float3 n1 = vnoiseGrad(mul(rot2, capUV));
    float2 g1 = float2(rot2._11 * n1.y + rot2._21 * n1.z, rot2._12 * n1.y + rot2._22 * n1.z);
    float2 cap2 = -(n0.yz * 0.5 + g1 * 0.25) * 0.028;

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
            float2 dp = inp.world.xy - g_padShadows[i].xy;
            float rLim = rad * 1.16;
            if (dot(dp, dp) < rLim * rLim) {
                float d = length(dp) / rad;
                padAO = min(padAO, lerp(0.46, 1.0, smoothstep(0.86, 1.15, d)));
            }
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
    // Fast 2-octave canopy foliage noise (replaces 4-octave gnoise fbm)
    float foliage1 = vnoise(canopyUV) * 0.64 + vnoise(mul(rot2, canopyUV)) * 0.36;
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

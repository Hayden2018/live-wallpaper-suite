// bed_dynamic.hlsl
// Ultra-fast per-frame fullscreen pass reading the cached DoF-blurred static
// riverbed + 220 boulders (m_bedCacheTex, RGBA16F where A = worldZ) and
// applying ONLY dynamic underwater caustics + projected koi & lily pad shadows.

#include "common.hlsli"

Texture2D    g_bedCacheTex : register(t0);
Texture2D    g_rippleTex   : register(t1);
SamplerState g_sampLinear  : register(s0);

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
    float4 cached = g_bedCacheTex.Sample(g_sampLinear, inp.uv);
    float worldZ = cached.a;

    // Exact ray reconstruction for axis-aligned top-down perspective camera:
    // g_objPosScale.x = tanHalfFov * aspect, .y = tanHalfFov, .z = camDist
    float2 ndc = float2(inp.uv.x * 2.0 - 1.0, 1.0 - inp.uv.y * 2.0);
    float viewDist = g_objPosScale.z - worldZ;
    float2 worldXY = ndc * viewDist * g_objPosScale.xy;

    float invLz = rcp(max(0.3, g_lightDir.z));
    float shadow = 1.0;

    // Soft projected shadows from all active swimming koi (up to 16)
    [unroll]
    for (int i = 0; i < 16; ++i) {
        if (g_koiDepths[i].y > 0.5) {
            float dz = max(0.05, g_koiDepths[i].x - worldZ);
            float2 proj = g_koiShadows[i].xy - g_lightDir.xy * (dz * invLz);
            float2 d = worldXY - proj;
            float sc = g_koiShadows[i].w;
            float blur = 1.0 + dz * 0.48;
            float rx = 0.56 * sc * blur;
            float maxR = rx * 1.42;
            if (dot(d, d) < maxR * maxR) {
                float sa, ca;
                sincos(g_koiShadows[i].z, sa, ca);
                float2 local = float2(d.x * ca + d.y * sa, -d.x * sa + d.y * ca);
                float ry = 0.18 * sc * blur;
                float dist = length(float2(local.x / rx, local.y / ry));
                shadow = min(shadow, lerp(0.28, 1.0, smoothstep(0.34, 1.40, dist)));
            }
        }
    }

    // Soft projected shadows from all active floating lily pads (up to 12)
    [unroll]
    for (int j = 0; j < 12; ++j) {
        float rad = g_padShadows[j].z;
        if (rad > 0.01) {
            float dz = max(0.05, 0.02 - worldZ);
            float2 proj = g_padShadows[j].xy - g_lightDir.xy * (dz * invLz);
            float2 d = worldXY - proj;
            float rLim = rad * 1.29;
            if (dot(d, d) < rLim * rLim) {
                float dist = length(d) / rad;
                shadow = min(shadow, lerp(0.24, 1.0, smoothstep(0.66, 1.28, dist)));
            }
        }
    }

    float depth = max(0.0, -worldZ);
    float3 transmittance = exp(-depth * g_absorb.rgb * 0.52);
    float vig = 0.72 + 0.28 * (1.0 - smoothstep(0.55, 1.18, length(worldXY / (g_pondInfo.xy * 0.72))));
    float3 scatterTerm = g_scatter.rgb * (1.0 - transmittance) * vig;

    // Exact algebraic ambient/sun shadow decomposition (preserves cool ambient in shadows)
    float3 directStatic = max(0.0, cached.rgb - scatterTerm);
    float3 sunBase = g_sunColor.rgb * (g_lightDir.z * 0.88);
    float3 totalLight = max(float3(0.001, 0.001, 0.001), g_ambient.rgb + sunBase);
    float3 ambFrac = g_ambient.rgb / totalLight;
    float3 shadedBed = directStatic * lerp(ambFrac, 1.0, shadow) + scatterTerm;

    float3 tv = max(float3(0.001, 0.001, 0.001), transmittance * vig);
    float3 albedoEst = clamp(directStatic / (totalLight * tv), 0.05, 0.35);

    float2 rUV = (worldXY / g_pondInfo.xy) * 0.5 + 0.5;
    float2 rGrad = g_rippleTex.Sample(g_sampLinear, saturate(rUV)).gb;
    float3 caust = opticalCaustics(worldXY, g_resolutionTime.z, rGrad)
                 * g_pondInfo.z * 0.72 * (0.35 + 0.65 * g_lightDir.z) * shadow;

    float3 color = shadedBed + g_sunColor.rgb * caust * (0.28 + albedoEst * 1.15) * tv;
    return float4(color, 1.0);
}

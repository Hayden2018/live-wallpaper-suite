// sky.hlsl
// Deep-space 3D spherical backdrop rotating seamlessly with camera orientation:
// subtle dark Milky Way galactic dust lane + multi-layer crisp blackbody starfield
// controlled by the Star Density slider (zero UV pole pinching).

#include "common.hlsli"

struct VSOut {
    float4 pos : SV_POSITION;
    float2 ndc : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID) {
    VSOut o;
    float2 p = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    o.pos = float4(p, 0.9999, 1.0);
    o.ndc = p;
    return o;
}

// 3D spherical star lattice (pixel-crisp stars, blackbody color temperatures, gentle twinkle)
float3 StarLayer(float3 dir, float gridScale, float densityThreshold, float sizeScale, float brightness, float timeSec) {
    float3 p = dir * gridScale;
    float3 cell = floor(p);
    float3 f = frac(p);

    float3 rnd = hash33(cell);
    if (rnd.x < densityThreshold) return 0.0;

    float3 starPos = 0.18 + 0.64 * hash33(cell + 17.31);
    float d = length(f - starPos);

    float rad = (0.045 + 0.065 * rnd.y) * sizeScale;
    float core = exp(-(d * d) / max(1e-5, rad * rad));
    float mag = pow(saturate((rnd.x - densityThreshold) / max(0.01, 1.0 - densityThreshold)), 1.6);

    // Subtle scintillation
    float twk = 0.88 + 0.12 * sin(timeSec * (1.2 + rnd.z * 2.8) + rnd.y * 50.0);

    // Blackbody star tint: blue-white, pure white, warm gold, soft amber
    float temp = rnd.z;
    float3 col = (temp < 0.25) ? float3(0.72, 0.84, 1.08)
               : (temp < 0.65) ? float3(0.98, 0.98, 1.00)
               : (temp < 0.88) ? float3(1.05, 0.92, 0.74)
                               : float3(1.08, 0.74, 0.56);

    return col * core * (0.28 + 0.95 * mag) * brightness * twk;
}

float4 PSMain(VSOut inp) : SV_TARGET {
    // Reconstruct exact world-space 3D ray direction from NDC
    float4 pNear = mul(g_invVp, float4(inp.ndc, 0.0, 1.0));
    float4 pFar  = mul(g_invVp, float4(inp.ndc, 1.0, 1.0));
    float3 rayDir = normalize(pFar.xyz / pFar.w - pNear.xyz / pNear.w);

    // Deep cosmic void base (subtle navy-black richness, never harsh gray)
    float3 col = float3(0.0045, 0.0062, 0.0115);

    // Tilted Galactic plane sweeping gracefully diagonally behind the default Solar System view
    float3 galUp   = normalize(float3(-0.36, 0.78, 0.51));
    float3 galEast = normalize(cross(galUp, float3(0.0, 0.0, 1.0)));
    float3 galNorth = cross(galUp, galEast);
    float galLat = dot(rayDir, galUp);
    float bandMask = exp(-galLat * galLat * 12.0);

    float3 mwCoord = float3(dot(rayDir, galEast), galLat * 2.4, dot(rayDir, galNorth));
    float mwCloud = fbm3D_3(mwCoord * 3.2 + float3(2.4, 0.0, -1.7));
    float mwDust  = fbm3D_3(mwCoord * 6.5 + float3(-5.1, 1.2, 3.8));
    // Dark Rift dust lane carving organically down the center of the Milky Way
    float darkRift = 1.0 - smoothstep(0.42, 0.74, mwDust) * exp(-galLat * galLat * 52.0) * 0.78;
    float mwDensity = bandMask * smoothstep(0.28, 0.76, mwCloud) * darkRift;

    float3 mwWarm = float3(0.062, 0.052, 0.082);
    float3 mwCool = float3(0.026, 0.044, 0.080);
    col += lerp(mwCool, mwWarm, smoothstep(0.35, 0.72, mwCloud)) * mwDensity * (0.45 + 0.55 * g_resParams.z);

    // Crisp multi-layer procedural starfield modulated by Star Density slider
    float sd = saturate(g_resParams.z);
    if (sd > 0.005) {
        float t = g_eyePosTime.w;
        float tFine   = lerp(0.992, 0.80, sd);
        float tMed    = lerp(0.995, 0.89, sd);
        float tBright = lerp(0.998, 0.962, sd);

        // Extra faint star clusters concentrated subtly inside the Milky Way band
        float mwBoost = 1.0 + mwDensity * 1.4;
        col += StarLayer(rayDir, 230.0, tFine,   0.95, 0.55 * mwBoost, t);
        col += StarLayer(rayDir, 145.0, tMed,    1.05, 0.95 * mwBoost, t);
        col += StarLayer(rayDir,  82.0, tBright, 1.15, 1.65,           t);
    }

    return float4(col, 1.0);
}

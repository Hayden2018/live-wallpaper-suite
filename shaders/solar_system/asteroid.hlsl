// asteroid.hlsl
// GPU-instanced 3D rocky Asteroid Belt (2,200 tumbling irregular asteroids in 1 draw call!)
// plus a very subtle sunlit zodiacal dust ribbon between Mars and Jupiter.

#include "common.hlsli"

// ===========================================================================
// 1. Instanced 3D Tumbling Rocky Asteroids
// ===========================================================================
struct VSIn {
    // Per-vertex irregular rock mesh (slot 0)
    float3 pos       : POSITION;
    float3 norm      : NORMAL;
    // Per-instance orbital & spin parameters (slot 1)
    float4 orbitData : TEXCOORD0; // x = orbitRad, y = baseAngle, z = omegaAccurate, w = omegaUniform
    float4 shapeData : TEXCOORD1; // x = yOffset, y = scale, z = spinSpeed, w = seed
    float4 axisData  : TEXCOORD2; // xyz = normalized spin axis, w = tintShade
};

struct PSIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 norm  : TEXCOORD1;
    float  shade : TEXCOORD2;
};

float3 RotateAxis(float3 v, float3 axis, float ang) {
    float c = cos(ang), s = sin(ang);
    return v * c + cross(axis, v) * s + axis * dot(axis, v) * (1.0 - c);
}

PSIn VSAsteroid(VSIn inp) {
    // g_simParams.x = accumulated accurate days, g_simParams.y = accumulated uniform seconds
    float orbitAng = inp.orbitData.y
                   + g_simParams.x * inp.orbitData.z
                   + g_simParams.y * inp.orbitData.w;

    float r = inp.orbitData.x;
    float3 center = float3(cos(orbitAng) * r, inp.shapeData.x, sin(orbitAng) * r);

    // Non-uniform per-asteroid stretching + continuous slow 3D tumbling
    float3 seedHash = hash33(float3(inp.shapeData.w, inp.orbitData.x, inp.orbitData.y));
    float3 stretch = float3(0.75 + 0.55 * seedHash.x, 0.65 + 0.55 * seedHash.y, 0.75 + 0.55 * seedHash.z);
    float spinAng = g_eyePosTime.w * inp.shapeData.z + inp.shapeData.w * 6.28318;
    float3 axis = normalize(inp.axisData.xyz);

    float3 localP = RotateAxis(inp.pos * stretch, axis, spinAng) * inp.shapeData.y;
    float3 localN = normalize(RotateAxis(inp.norm / stretch, axis, spinAng));

    PSIn o;
    o.world = center + localP;
    o.norm  = localN;
    o.shade = inp.axisData.w;
    o.svPos = mul(g_vp, float4(o.world, 1.0));
    return o;
}

float4 PSAsteroid(PSIn inp) : SV_TARGET {
    float3 N = normalize(inp.norm);
    float3 L = normalize(-inp.world);
    float ndl = max(0.0, dot(N, L));

    float3 baseCol = lerp(float3(0.24, 0.23, 0.22), float3(0.46, 0.41, 0.35), inp.shade);
    float3 lit = baseCol * (float3(0.045, 0.052, 0.068) + float3(1.32, 1.26, 1.18) * ndl);
    return float4(lit, 1.0);
}

// ===========================================================================
// 2. Subtle Sunlit Asteroid Belt Dust Glow
// ===========================================================================
struct VSDustIn {
    float3 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

struct PSDustIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
    float2 uv    : TEXCOORD1;
};

PSDustIn VSBeltDust(VSDustIn inp) {
    PSDustIn o;
    float4 wPos = mul(g_model, float4(inp.pos, 1.0));
    o.world = wPos.xyz;
    o.uv    = inp.uv;
    o.svPos = mul(g_vp, wPos);
    return o;
}

float4 PSBeltDust(PSDustIn inp) : SV_TARGET {
    float u = inp.uv.x;
    // Soft bell curve across the belt width so edges vanish smoothly
    float profile = sin(u * 3.14159265);
    profile = profile * profile;
    float wispy = 0.72 + 0.28 * fbm3D_3(inp.world * 0.45 + float3(0.0, g_eyePosTime.w * 0.008, 0.0));
    float3 col = float3(0.52, 0.56, 0.68) * profile * wispy * 0.11;
    return float4(col, profile * 0.14);
}

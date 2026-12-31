// ring.hlsl
// Renders translucent planetary rings (Saturn's multi-band icy ring system with
// Cassini & Encke divisions, plus Uranus's faint tilted gossamer ring) with
// real analytical planet-sphere shadow cast across the back of the rings!

#include "common.hlsli"

struct VSIn {
    float3 pos : POSITION;
    float2 uv  : TEXCOORD0; // x = normalized radial [0..1], y = angle
};

struct PSIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
    float2 uv    : TEXCOORD1;
};

PSIn VSMain(VSIn inp) {
    PSIn o;
    float4 wPos = mul(g_model, float4(inp.pos, 1.0));
    o.world = wPos.xyz;
    o.uv    = inp.uv;
    o.svPos = mul(g_vp, wPos);
    return o;
}

float4 PSMain(PSIn inp) : SV_TARGET {
    float u = inp.uv.x; // 0 = inner edge, 1 = outer edge
    int isUranus = (g_planetInfo.x > 6.5) ? 1 : 0;

    float3 planetCenter = mul(g_model, float4(0.0, 0.0, 0.0, 1.0)).xyz;
    float planetRad = g_planetInfo.y;
    float3 L = normalize(-inp.world); // toward Sun at (0,0,0)

    // Analytical ray-sphere shadow cast by the planet onto its own rings!
    float3 rel = inp.world - planetCenter;
    float proj = dot(rel, L);
    float shadow = 1.0;
    if (proj < 0.0) {
        // Point is on the anti-solar side of the planet; check perpendicular distance to Sun ray
        float3 closest = rel - L * proj;
        float dist = length(closest);
        shadow = smoothstep(planetRad * 0.94, planetRad * 1.04, dist);
    }

    float3 ringCol;
    float alpha;

    if (isUranus == 1) {
        // Uranus: faint, delicate icy-slate gossamer rings
        float bands = pow(0.5 + 0.5 * sin(u * 48.0), 3.0) * 0.6 + 0.4;
        float edgeFade = smoothstep(0.0, 0.14, u) * (1.0 - smoothstep(0.84, 1.0, u));
        ringCol = float3(0.58, 0.72, 0.78);
        alpha = edgeFade * bands * 0.28;
    } else {
        // Saturn: iconic C-ring (faint inner), dense bright B-ring, dark Cassini Division, A-ring + Encke gap
        float cRing = smoothstep(0.0, 0.06, u) * (1.0 - smoothstep(0.22, 0.26, u)) * 0.34;
        float bRing = smoothstep(0.22, 0.26, u) * (1.0 - smoothstep(0.56, 0.59, u)) * 0.92;
        float aRing = smoothstep(0.64, 0.67, u) * (1.0 - smoothstep(0.95, 1.00, u)) * 0.72;
        float encke = 1.0 - smoothstep(0.86, 0.875, u) * (1.0 - smoothstep(0.885, 0.90, u)) * 0.85;

        // Fine concentric icy ringlets
        float fine1 = 0.82 + 0.18 * sin(u * 140.0 + sin(u * 32.0));
        float fine2 = 0.88 + 0.12 * cos(u * 290.0);
        float density = (cRing + bRing + aRing * encke) * fine1 * fine2;

        float3 colInner = float3(0.58, 0.53, 0.46);
        float3 colBright = float3(0.95, 0.88, 0.74);
        float3 colOuter = float3(0.76, 0.71, 0.62);
        ringCol = lerp(colInner, colBright, smoothstep(0.18, 0.35, u));
        ringCol = lerp(ringCol, colOuter, smoothstep(0.58, 0.78, u));
        ringCol *= (0.88 + 0.20 * sin(u * 85.0));

        alpha = saturate(density);
    }

    if (alpha < 0.005) discard;

    // Subtle sunlit scattering + ~5% cosmic ambient in Saturn's shadow
    float3 lit = ringCol * (float3(0.05, 0.06, 0.08) + float3(1.38, 1.32, 1.22) * shadow);
    return float4(lit, alpha);
}

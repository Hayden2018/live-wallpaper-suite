// shaders/fireworks/particles.hlsl
// GPU-instanced HDR velocity-aligned firework streaks, rockets, twinkling strobes,
// water-reflected spark glints, and delicate firelit smoke puffs.

#include "common.hlsli"

struct ParticleInstIn {
    float4 posPrev : INST0; // xy = curr world pos, zw = prev world pos
    float4 colInt  : INST1; // rgb = HDR color, a = brightness / alpha
    float4 meta    : INST2; // x = size, y = life01, z = seed, w = strobeFreq
};

struct VSParticleOut {
    float4 pos    : SV_POSITION;
    float2 quadUV : TEXCOORD0; // [-1..+1] across quad
    float4 color  : TEXCOORD1; // rgb = HDR color, a = alpha
    float4 meta   : TEXCOORD2; // x = streakLenRatio, y = life01, z = seed, w = clipY
};

static const float2 kQuadCorners[6] = {
    float2(-1.0, -1.0), float2( 1.0, -1.0), float2( 1.0,  1.0),
    float2(-1.0, -1.0), float2( 1.0,  1.0), float2(-1.0,  1.0)
};

VSParticleOut VSParticles(uint vid : SV_VertexID, ParticleInstIn inst) {
    VSParticleOut o;
    float2 corner = kQuadCorners[vid % 6];

    bool isRefl = (uPostParams.w > 0.5);
    float2 p0 = inst.posPrev.xy;
    float2 p1 = inst.posPrev.zw;

    if (isRefl) {
        // Mirror across waterline wy = 0 with subtle animated horizontal ripple wobble!
        float time = uResTime.z;
        float wShift = sin(p0.x * 24.0 + p0.y * 42.0 - time * 2.6) * (0.008 + 0.014 * saturate(p0.y));
        p0 = float2(p0.x + wShift, -p0.y * 0.42);
        p1 = float2(p1.x + wShift, -p1.y * 0.42);
    }

    float2 seg = p0 - p1;
    float segLen = length(seg);
    float baseSize = inst.meta.x * (isRefl ? 1.55 : 1.0);

    float2 fwd = (segLen > 1e-5) ? (seg / segLen) : float2(0.0, 1.0);
    float2 side = float2(-fwd.y, fwd.x);

    // Velocity-stretched glowing capsule quad (or symmetric square for smoke / stationary glints)
    float halfLen = max(baseSize, segLen * 0.5 + baseSize);
    float2 center = 0.5 * (p0 + p1);
    float2 worldPos = center + fwd * (corner.y * halfLen) + side * (corner.x * baseSize);

    float2 uv = WorldToScreenUV(worldPos);
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    o.quadUV = corner;

    // Gentle strobe sparkle modulation if strobeFreq > 0
    float strobe = 1.0;
    if (inst.meta.w > 0.5) {
        float ph = uResTime.z * inst.meta.w + inst.meta.z * 62.83;
        strobe = 0.25 + 0.95 * pow(max(0.0, 0.5 + 0.5 * sin(ph)), 3.0);
    }

    float reflAtten = isRefl ? (0.36 * exp(-max(0.0, -center.y) * 5.2)) : 1.0;
    o.color = float4(inst.colInt.rgb * strobe * reflAtten, inst.colInt.a * reflAtten);
    o.meta  = float4(halfLen / max(1e-4, baseSize), inst.meta.y, inst.meta.z, worldPos.y);
    return o;
}

float4 PSSparks(VSParticleOut inp) : SV_TARGET {
    // Strictly clip sky particles above waterline and reflected particles below waterline!
    bool isRefl = (uPostParams.w > 0.5);
    if (!isRefl && inp.meta.w < 0.0) discard;
    if ( isRefl && inp.meta.w > 0.0) discard;

    // Tapered slender filament: razor-bright star head at q.y = +1 tapering delicately down to tail q.y = -1!
    float aspectLen = max(1.0, inp.meta.x);
    float2 q = inp.quadUV;
    float headT = saturate(q.y * 0.5 + 0.5); // 0 = tail, 1 = leading star tip
    float widthTaper = lerp(0.45, 1.0, pow(headT, 0.55));
    float yCap = max(0.0, (abs(q.y) * aspectLen) - (aspectLen - 1.0));
    float d = length(float2(q.x / max(0.15, widthTaper), yCap));
    if (d > 1.0) discard;

    // Bright comet tip + sleek tapering luminous streak
    float headBias = lerp(0.10, 1.0, pow(headT, 1.35));
    float tipSpot  = exp(-length(float2(q.x, (q.y - (1.0 - 1.0 / aspectLen)) * aspectLen)) * 3.8);
    float core = exp(-d * d * 9.5);
    float halo = exp(-d * d * 2.4) * 0.42;

    // Pure jewel-saturated HDR trail with crisp pinpoint white-hot star tip (resists ACES desaturation!)
    float3 hdr = inp.color.rgb * (halo * 0.95 + core * 1.25)
               + float3(1.0, 0.97, 0.92) * (tipSpot * 0.36) * saturate(inp.color.a);
    hdr *= headBias;
    return float4(hdr, 1.0);
}

float4 PSSmoke(VSParticleOut inp) : SV_TARGET {
    if (inp.meta.w < 0.0) discard;
    float d = length(inp.quadUV);
    if (d > 1.0) discard;

    float radial = smoothstep(1.0, 0.12, d);
    float n = Fbm3(inp.quadUV * 2.1 + float2(inp.meta.z * 19.3, inp.meta.y * 0.8));
    float wisp = radial * radial * smoothstep(0.22, 0.78, n);
    float alpha = saturate(wisp * inp.color.a);
    if (alpha < 0.002) discard;

    return float4(inp.color.rgb, alpha);
}

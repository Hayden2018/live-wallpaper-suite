// particles.hlsl
// GPU-instanced billboards for:
//   1. Hundreds of glowing sparks & fluttering flat glowing ash flakes curling upward
//      on convective vortex turbulence (cooling white-gold -> vivid orange -> ember red)
//   2. Delicate translucent firelit smoke wisps curling above the flame tips

#include "common.hlsli"

Texture2D<float> gSceneDepth : register(t0);

struct SparkInst {
    float4 posSize : INST0; // xyz = world pos, w = size
    float4 velLife : INST1; // xyz = velocity,  w = life01 (0=fresh hot, 1=fading cool)
    float4 extra   : INST2; // x = heat, y = seed, z = kind (0=spark, 0.5=ashFlake, 1=smoke), w = opacity
};

struct ParticleVSOut {
    float4 clipPos : SV_Position;
    float2 uv      : TEXCOORD0;
    float4 info    : TEXCOORD1; // x = life01, y = heat, z = seed, w = opacity
    float  kind    : TEXCOORD2;
    float  viewZ   : TEXCOORD3;
};

static const float2 QUAD_POS[6] = {
    float2(-1.0, -1.0), float2( 1.0, -1.0), float2( 1.0,  1.0),
    float2(-1.0, -1.0), float2( 1.0,  1.0), float2(-1.0,  1.0)
};

ParticleVSOut VSParticles(uint vid : SV_VertexID, SparkInst inst) {
    ParticleVSOut o;
    float2 q = QUAD_POS[vid];
    float3 center = inst.posSize.xyz;
    float size = inst.posSize.w;
    float kind = inst.extra.z;

    float3 camR = gCamRight.xyz;
    float3 camU = gCamUp.xyz;
    float3 worldPos = center;

    if (kind < 0.25) {
        // Fast glowing wood spark: velocity-aligned streak
        float3 vel = inst.velLife.xyz;
        float speed = length(vel);
        float3 dir = (speed > 0.05) ? (vel / speed) : camU;
        float3 viewDir = normalize(center - gEyePosTime.xyz);
        float3 side = cross(dir, viewDir);
        float sideLen = length(side);
        side = (sideLen > 1e-4) ? (side / sideLen) : camR;
        float3 upAxis = normalize(cross(viewDir, side));

        float stretch = 1.0 + clamp(speed * 0.55, 0.0, 2.3);
        worldPos = center + side * (q.x * size) + upAxis * (q.y * size * stretch);
    } else if (kind < 0.75) {
        // Tumbling flat glowing ash flake: irregular aspect ratio + gentle flutter rotation
        float time = gEyePosTime.w;
        float ang = inst.extra.y * TWO_PI + time * (2.6 + 3.8 * inst.extra.y);
        float ca = cos(ang), sa = sin(ang);
        float2 qr = float2(q.x * ca - q.y * sa, q.x * sa + q.y * ca);
        float flutter = 0.45 + 0.55 * abs(sin(time * (4.2 + 4.5 * inst.extra.y) + inst.extra.y * 19.0));
        worldPos = center + (camR * qr.x * 1.45 + camU * qr.y * flutter) * size;
    } else {
        // Translucent smoke wisp
        float ang = inst.extra.y * TWO_PI + inst.velLife.w * 1.15 * ((inst.extra.y > 0.5) ? 1.0 : -1.0);
        float ca = cos(ang), sa = sin(ang);
        float2 qr = float2(q.x * ca - q.y * sa, q.x * sa + q.y * ca);
        worldPos = center + (camR * qr.x + camU * qr.y) * size;
    }

    o.clipPos = mul(gViewProj, float4(worldPos, 1.0));
    o.uv      = q;
    o.info    = float4(inst.velLife.w, inst.extra.x, inst.extra.y, inst.extra.w);
    o.kind    = kind;
    o.viewZ   = length(worldPos - gEyePosTime.xyz);
    return o;
}

float4 PSSparks(ParticleVSOut input) : SV_Target {
    float2 uv = input.uv;
    float r2 = dot(uv, uv);
    if (r2 > 1.0) discard;

    // Occlude behind foreground stones/logs cleanly using scene depth
    float2 screenUV = input.clipPos.xy * gResolution.zw;
    float sceneDepth = gSceneDepth.Load(int3((int2)input.clipPos.xy, 0));
    float2 ndc = float2(screenUV.x * 2.0 - 1.0, 1.0 - screenUV.y * 2.0);
    float4 scClip = mul(gInvViewProj, float4(ndc, sceneDepth, 1.0));
    float3 scWorld = scClip.xyz / max(scClip.w, 1e-5);
    float sceneDist = length(scWorld - gEyePosTime.xyz);
    float depthVis = saturate((sceneDist - input.viewZ + 0.04) * 14.0);
    if (depthVis <= 0.01) discard;

    float life = saturate(input.info.x);
    float heat = input.info.y;
    float seed = input.info.z;
    float opac = input.info.w;
    float time = gEyePosTime.w;

    float fadeIn  = smoothstep(0.0, 0.06, life);
    float fadeOut = 1.0 - smoothstep(0.68, 1.0, life);

    if (input.kind > 0.25) {
        // Drifting glowing wood-ash flake: irregular ember edge that glows orange-red as it tumbles!
        float flakeNoise = Noise2D(uv * 2.8 + seed * 17.3);
        float shape = smoothstep(0.95, 0.22, sqrt(r2) + (flakeNoise - 0.5) * 0.42);
        if (shape < 0.02) discard;
        float glowPulse = 0.42 + 0.58 * pow(0.5 + 0.5 * sin(time * (5.5 + 7.0 * seed) + seed * 31.0), 1.6);
        float temp = saturate(heat * (0.64 - life * 0.56));
        float3 col = BlackbodyFireColor(temp);
        float hdr = lerp(0.55, 2.35, temp) * shape * glowPulse * opac * depthVis;
        return float4(col * hdr * fadeIn * fadeOut, 0.0);
    }

    // Crisp pinpoint glowing spark core + delicate warm halo
    float core = exp(-r2 * 18.0);
    float halo = exp(-r2 * 4.5) * 0.24;
    float tumble = 0.58 + 0.42 * sin(time * (10.0 + 14.0 * seed) + seed * 40.0);

    float temp = saturate(heat * (0.86 - life * 0.82));
    float3 col = BlackbodyFireColor(temp);
    float hdr = lerp(0.95, 4.1, temp * temp) * (core + halo) * tumble * opac * depthVis;

    return float4(col * hdr * fadeIn * fadeOut, 0.0);
}

float4 PSSmoke(ParticleVSOut input) : SV_Target {
    float2 uv = input.uv;
    float r2 = dot(uv, uv);
    if (r2 > 1.0) discard;

    float life = saturate(input.info.x);
    float seed = input.info.z;
    float opac = input.info.w;
    float time = gEyePosTime.w;

    float2 screenUV = input.clipPos.xy * gResolution.zw;
    float sceneDepth = gSceneDepth.Load(int3((int2)input.clipPos.xy, 0));
    float2 ndc = float2(screenUV.x * 2.0 - 1.0, 1.0 - screenUV.y * 2.0);
    float4 scClip = mul(gInvViewProj, float4(ndc, sceneDepth, 1.0));
    float3 scWorld = scClip.xyz / max(scClip.w, 1e-5);
    float sceneDist = length(scWorld - gEyePosTime.xyz);
    float depthSoft = saturate((sceneDist - input.viewZ + 0.15) * 2.8);

    float2 nUV = uv * 1.95 + float2(seed * 11.3, -time * 0.28 + seed * 5.7);
    float wisp1 = Noise2D(nUV) * 0.65 + Noise2D(nUV * 2.04 + float2(17.1, 31.7)) * 0.35;
    float wisp2 = Noise2D(nUV * 1.95 + float2(wisp1 * 1.15, -wisp1 * 0.90));

    float radial = smoothstep(1.0, 0.12, sqrt(r2));
    float density = radial * smoothstep(0.28, 0.82, wisp1 * 0.55 + wisp2 * 0.62);

    float fadeIn  = smoothstep(0.0, 0.20, life);
    float fadeOut = pow(1.0 - life, 1.60);
    float alpha   = density * fadeIn * fadeOut * opac * depthSoft;
    if (alpha < 0.002) discard;

    float underLit = saturate(0.76 - uv.y * 0.58) * (1.0 - smoothstep(0.08, 0.72, life));
    float firePower = (0.30 + 1.10 * gSettings.x) * gFireState.w;
    int mood = (int)round(gSettings.w);
    float3 nightSmoke = (mood == 1) ? float3(0.042, 0.062, 0.102) : float3(0.016, 0.025, 0.044);
    float3 warmLit    = FirelightColor() * (0.26 * firePower);
    float3 col = lerp(nightSmoke, warmLit, saturate(underLit * 0.85));

    return float4(col, alpha);
}

// flames.hlsl
// Cinema-Quality 68-Step Volumetric 3D Raymarched HDR Flame Tongues.
// Uses divergence-free-inspired 3D curl turbulence, electric-blue gas combustion
// base -> compact incandescent yellow-white core -> lush fiery orange billowing
// ribbons -> dark soot-edged smoky outer tips, depth-clipped seamlessly against
// the hardware R32_TYPELESS scene depth buffer (gSceneDepth) so flames wrap
// organically around and lick between the 3D charred wood logs!

#include "common.hlsli"

Texture2D<float> gSceneDepth : register(t0);

struct FlameVSIn {
    float3 pos : POSITION;
};

struct FlameVSOut {
    float4 clipPos  : SV_Position;
    float3 worldPos : TEXCOORD0;
};

FlameVSOut VSFlames(FlameVSIn v) {
    FlameVSOut o;
    o.worldPos = v.pos;
    o.clipPos  = mul(gViewProj, float4(v.pos, 1.0));
    return o;
}

bool IntersectFlameVolume(float3 ro, float3 rd, float3 center, float3 radii, out float tNear, out float tFar) {
    float3 oc = (ro - center) / radii;
    float3 rdn = rd / radii;
    float a = dot(rdn, rdn);
    float b = dot(oc, rdn);
    float c = dot(oc, oc) - 1.0;
    float disc = b * b - a * c;
    if (disc < 0.0) {
        tNear = 0.0;
        tFar = 0.0;
        return false;
    }
    float s = sqrt(disc);
    tNear = max(0.0, (-b - s) / a);
    tFar  = (-b + s) / a;
    return tFar > tNear;
}

// Fast 3D swirling curl-like offset for billowing turbulent fire vortices
float3 EvalFireCurl(float3 p, float time) {
    float e = 0.18;
    float nX1 = Noise3D(p + float3(0.0, e, 0.0)) - Noise3D(p - float3(0.0, e, 0.0));
    float nX2 = Noise3D(p + float3(0.0, 0.0, e) + 17.3) - Noise3D(p - float3(0.0, 0.0, e) + 17.3);
    float nY1 = Noise3D(p + float3(0.0, 0.0, e) + 31.7) - Noise3D(p - float3(0.0, 0.0, e) + 31.7);
    float nY2 = Noise3D(p + float3(e, 0.0, 0.0) + 11.1) - Noise3D(p - float3(e, 0.0, 0.0) + 11.1);
    float nZ1 = Noise3D(p + float3(e, 0.0, 0.0) + 43.2) - Noise3D(p - float3(e, 0.0, 0.0) + 43.2);
    float nZ2 = Noise3D(p + float3(0.0, e, 0.0) + 23.9) - Noise3D(p - float3(0.0, e, 0.0) + 23.9);
    float swirlPhase = 0.12 * sin(time * 3.1 + p.y * 2.0);
    return float3(nX1 - nX2 + swirlPhase, (nY1 - nY2) * 0.45, nZ1 - nZ2);
}

// Returns float3(flameDensity, temperature01, sootTipDensity)
float3 EvalCinemaFlame(float3 p, float time, float fireInt, float breeze, float stoke) {
    // Slightly tuck the lowest fire core behind the crossed foreground teepee logs
    // so dark charred logs stand in dramatic silhouette against blazing flames!
    float tuckZ = -0.07 * smoothstep(0.42, 0.0, p.y);
    float3 pAdj = float3(p.x, p.y, p.z - tuckZ);

    float heightScale = (1.02 + 0.84 * fireInt) * (1.0 + 0.46 * stoke);
    float yNorm = pAdj.y / max(heightScale, 0.25);
    if (yNorm < -0.04 || yNorm > 1.44) return float3(0.0, 0.0, 0.0);

    // Wind lean & energetic rising vortex sway
    float swayWind = (0.12 + 0.42 * breeze) * gFireExtra.y;
    float swayOsc  = 0.11 * sin(time * 5.4 - yNorm * 6.4) + 0.06 * cos(time * 9.2 - yNorm * 9.8);
    float swayZ    = 0.08 * cos(time * 4.6 - yNorm * 5.4);
    float2 lean = float2(swayWind * yNorm * yNorm + swayOsc * yNorm, swayZ * yNorm);
    float3 q = float3(pAdj.x - lean.x, pAdj.y, pAdj.z - lean.y);

    // Upward buoyant advection + strong 2-scale 3D curl turbulence
    float riseSpeed = 3.35 + 1.65 * fireInt + 1.95 * stoke;
    float3 adv1 = float3(q.x * 2.65, q.y * 1.55 - time * riseSpeed, q.z * 2.65);
    float3 adv2 = float3(q.x * 5.40, q.y * 3.40 - time * (riseSpeed * 1.48), q.z * 5.40);

    float3 curl1 = EvalFireCurl(adv1, time) * 0.56;
    float3 curl2 = EvalFireCurl(adv2, time * 1.35) * 0.24;
    float3 qw = q + (curl1 + curl2) * (0.24 + 1.32 * saturate(yNorm));

    // Sculpted multi-tongue silhouette: narrower heart + 7 agile separated licking tongues!
    float mainRad = max(0.038, 0.31 * pow(max(0.001, 1.0 - yNorm * 0.86), 0.82));
    float dMain = length(qw.xz) / mainRad;
    float tongueField = 1.0 - smoothstep(0.16, 0.96, dMain);

    [loop]
    for (int i = 0; i < 7; ++i) {
        float fi = (float)i;
        float ang = fi * 0.8976 + 0.18 + 0.38 * sin(time * (2.6 + fi * 0.48) + fi * 2.3);
        float radBase = 0.20 + 0.20 * frac(fi * 0.67 + 0.14) + 0.05 * sin(time * 4.4 + fi * 1.7);
        float tHeight = (0.48 + 0.52 * frac(fi * 0.618 + 0.26)) * (0.82 + 0.26 * sin(time * (6.4 + fi * 1.12) + fi));
        float ty = yNorm / max(tHeight, 0.2);
        if (ty > 0.0 && ty < 1.24) {
            // Tongues spiral outward slightly as they lick around logs, then converge upward
            float2 cOff = float2(cos(ang), sin(ang)) * radBase * (1.0 - ty * 0.46);
            float tRad = (0.14 + 0.048 * frac(fi * 0.43)) * pow(max(0.001, 1.0 - ty * 0.88), 0.84);
            float dt = length(qw.xz - cOff) / max(tRad, 0.026);
            tongueField = max(tongueField, (1.0 - smoothstep(0.12, 0.94, dt)) * (1.0 - smoothstep(0.62, 1.16, ty)));
        }
    }

    // Crisp billowing shear ribbons + turbulent dark air cutouts between flame tendrils!
    float turb     = Fbm3D(float3(qw.x * 4.3, qw.y * 2.8 - time * (riseSpeed * 1.28), qw.z * 4.3), 4);
    float fineFil  = Noise3D(float3(qw.x * 9.5, qw.y * 4.6 - time * (riseSpeed * 1.90), qw.z * 9.5));
    float cutout   = Fbm3D(float3(qw.x * 3.2 + 5.1, qw.y * 2.1 - time * (riseSpeed * 1.05), qw.z * 3.2 - 3.7), 3);
    float ridged   = 1.0 - abs(turb * 2.0 - 1.0);
    float sharpRib = pow(saturate(ridged), 1.45);

    // Combine tongues with sharp turbulent ridges and carve real negative-space pockets
    float rawShape = tongueField * 0.74 + sharpRib * 0.48 + fineFil * 0.18 - cutout * (0.28 + 0.24 * saturate(yNorm));

    // Crisp photographic flame edges (narrow smoothstep band = razor-licking tendrils, not soft fog!)
    float edgeLo    = 0.27 + 0.36 * saturate(yNorm);
    float flameEdge = smoothstep(edgeLo, edgeLo + 0.22, rawShape);

    // Thin dark soot-smoke wisps curling off the cooling outer tips
    float sootEdge  = smoothstep(edgeLo - 0.10, edgeLo + 0.08, rawShape) * (1.0 - flameEdge * 0.90)
                    * smoothstep(0.38, 0.88, yNorm);

    float baseFade = smoothstep(0.015, 0.14, yNorm);
    float topFade  = 1.0 - smoothstep(0.76, 1.34, yNorm);
    float density  = flameEdge * baseFade * topFade;
    float sootDens = sootEdge * smoothstep(0.30, 0.66, yNorm) * (1.0 - smoothstep(0.90, 1.40, yNorm));

    // Rich photographic chromatic temperature gradient:
    // Tight hot yellow-white reaction core deep inside logs -> vivid fiery tangerine ribbons -> deep scarlet curling tips!
    float coreProx = exp(-dot(q.xz, q.xz) * 16.0) * exp(-max(0.0, yNorm - 0.10) * 6.2);
    float temp = saturate(0.10 + 0.30 * density + 0.44 * coreProx + 0.22 * sharpRib + 0.10 * fineFil - 0.48 * yNorm + 0.13 * stoke);

    return float3(density, temp, sootDens);
}

float4 PSFlames(FlameVSOut input) : SV_Target {
    float2 screenUV = input.clipPos.xy * gResolution.zw;
    float3 ro = gEyePosTime.xyz;
    float3 rd = ReconstructWorldRay(screenUV);

    float sceneDepth = gSceneDepth.Load(int3((int2)input.clipPos.xy, 0));
    float2 ndc = float2(screenUV.x * 2.0 - 1.0, 1.0 - screenUV.y * 2.0);
    float4 sceneClip = mul(gInvViewProj, float4(ndc, sceneDepth, 1.0));
    float3 sceneWorld = sceneClip.xyz / max(sceneClip.w, 1e-5);
    float maxDist = length(sceneWorld - ro);

    float fireInt = gSettings.x;
    float breeze  = gSettings.z;
    float stoke   = gFireExtra.x;
    float time    = gEyePosTime.w;

    float heightScale = (0.98 + 0.82 * fireInt) * (1.0 + 0.46 * stoke);
    float3 volCenter  = gFireState.xyz + float3(gFireExtra.y * 0.15 * breeze, heightScale * 0.58, 0.0);
    float3 volRadii   = float3(1.06 + 0.22 * breeze, heightScale * 0.94 + 0.20, 1.06);

    float tNear = 0.0, tFar = 0.0;
    if (!IntersectFlameVolume(ro, rd, volCenter, volRadii, tNear, tFar)) {
        discard;
    }

    tFar = min(tFar, maxDist);
    if (tFar <= tNear + 0.01) {
        discard;
    }

    const int STEPS = 68;
    float dt = (tFar - tNear) / (float)STEPS;
    float jitter = InterleavedGradientNoise(input.clipPos.xy + gPostParams.w * 5.588238);
    float t = tNear + jitter * dt;

    float3 accumLight = float3(0.0, 0.0, 0.0);
    float transmittance = 1.0;

    [loop]
    for (int i = 0; i < STEPS; ++i) {
        if (transmittance < 0.03) break;

        float3 pWorld = ro + rd * t;
        float3 pLocal = pWorld - gFireState.xyz;

        float3 sampleVal = EvalCinemaFlame(pLocal, time, fireInt, breeze, stoke);
        float dens = sampleVal.x;
        float temp = sampleVal.y;
        float soot = sampleVal.z;

        if (dens > 0.004 || soot > 0.004) {
            float depthSoft = saturate((maxDist - t) * 8.0);
            dens *= depthSoft;
            soot *= depthSoft;

            float3 fireCol = BlackbodyFireColor(temp);

            // Distinct electric-blue wood-gas pyrolysis fringe hugging the hot log gaps & outer base!
            float blueBase = smoothstep(0.26, 0.04, pLocal.y) * smoothstep(0.0, 0.06, pLocal.y)
                           * smoothstep(0.58, 0.16, length(pLocal.xz)) * smoothstep(0.75, 0.32, temp);
            fireCol = lerp(fireCol, float3(0.14, 0.44, 1.55), blueBase * 0.62);

            // Calibrated HDR emission: vivid crimson-orange licking tongues + crisp gold-white core without blowing out
            float hdrBoost = lerp(0.85, 2.35, temp * temp) * (0.68 + 0.46 * fireInt + 0.44 * stoke);
            float sigmaEmit = dens * 3.35;
            float sigmaSoot = soot * 1.35;
            float sigmaTot  = sigmaEmit + sigmaSoot;
            float stepAlpha = 1.0 - exp(-sigmaTot * dt);

            // Dark soot wisps faintly underlit with deep ember glow while gently darkening outer tips
            float3 sootTint = float3(0.06, 0.018, 0.005) * (0.4 + 0.6 * fireInt);
            float3 stepRad  = (fireCol * hdrBoost * sigmaEmit + sootTint * sigmaSoot) / max(sigmaTot, 1e-4);

            accumLight += transmittance * stepRad * stepAlpha;
            transmittance *= (1.0 - stepAlpha * 0.88);
        }

        t += dt;
    }

    float outAlpha = saturate(1.0 - transmittance);
    if (outAlpha < 0.003 && dot(accumLight, float3(1, 1, 1)) < 0.003) {
        discard;
    }

    return float4(accumLight, outAlpha * 0.90);
}

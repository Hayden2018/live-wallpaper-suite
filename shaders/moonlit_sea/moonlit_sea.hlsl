// moonlit_sea.hlsl (Pass 2 — Animated Sky Clouds & 3D Ocean)
// Composites the cached sky/moon/stars backdrop with subtle star twinkle and
// drifting moonlit clouds above the horizon, and shades a raymarched + 22-octave
// analytical ocean surface with Schlick Fresnel and GGX moonglade below it.

#include "common.hlsli"

Texture2D<float4> tSkyCache : register(t0);
SamplerState      sLinear   : register(s0);

// ---------------------------------------------------------------------------
// Multi-band directional ocean wave spectrum (smooth 3D swells + 22-octave analytical normals)
// ---------------------------------------------------------------------------

// Smoothly distance-faded large swell heightfield for 3D foreground raymarch parallax
float EvalSwellHeight(float2 xz, float time, float distFade) {
    float h = 0.0;
    float amp = 0.46 * distFade;
    float freq = 0.155;
    float speed = 0.60;

    static const float2 dirs[6] = {
        float2( 0.18,  0.98),
        float2(-0.42,  0.91),
        float2( 0.64,  0.77),
        float2(-0.78,  0.62),
        float2( 0.88, -0.47),
        float2(-0.25, -0.97)
    };

    [unroll]
    for (int i = 0; i < 6; ++i) {
        float phase = dot(xz, dirs[i]) * freq + time * speed + float(i) * 1.91;
        float s = sin(phase);
        float w = pow(max(s * 0.5 + 0.5, 0.0), 1.50) * 2.0 - 1.0;
        h += amp * w;

        amp *= 0.60;
        freq *= 1.48;
        speed *= 1.14;
    }
    return h;
}

// Analytical multi-band ocean surface normal (22 wave octaves, zero finite-difference aliasing)
// Returns float4(normal.xyz, crestAndFoam)
float4 EvalOceanSurface(float2 xz, float time, float dist) {
    float2 grad = float2(0.0, 0.0);
    float heightAccum = 0.0;
    float steepnessAccum = 0.0;

    float amp = 0.48;
    float freq = 0.155;
    float speed = 0.60;

    float angle = 0.22;
    [unroll]
    for (int i = 0; i < 22; ++i) {
        float2 d = float2(sin(angle), cos(angle));

        // Distance-aware Nyquist attenuation: tack-sharp foreground, silky non-aliasing horizon
        float lod = exp(-freq * dist * 0.0024);
        if (lod > 0.0015) {
            float phase = dot(xz, d) * freq + time * speed + float(i) * 2.37;
            float s = sin(phase);
            float c = cos(phase);

            float k = (i < 8) ? 1.45 : 1.18;
            float wBase = s * 0.5 + 0.5;
            float dw = k * pow(max(wBase, 0.001), k - 1.0) * c;

            float effAmp = amp * lod;
            grad += d * (effAmp * freq * dw);

            if (i < 7) {
                heightAccum += effAmp * (pow(max(wBase, 0.001), k) * 2.0 - 1.0);
            }
            if (i >= 3 && i < 13) {
                steepnessAccum += max(dw, 0.0) * effAmp * freq;
            }
        }

        angle += 2.3999632; // Golden angle eliminates any directional grid artifacts
        amp   *= (i < 6) ? 0.63 : 0.77;
        freq  *= (i < 6) ? 1.43 : 1.24;
        speed *= 1.08;
    }

    // Crisp foreground wind-driven analytical micro-capillary ripples (100% smooth, zero grid artifacts)
    float microFade = exp(-dist * 0.030);
    if (microFade > 0.005) {
        float mAngle = 0.75;
        float mFreq = 5.2;
        float mAmp = 0.014;
        float mSpeed = 2.4;
        [unroll]
        for (int m = 0; m < 4; ++m) {
            float2 md = float2(sin(mAngle), cos(mAngle));
            float mPhase = dot(xz, md) * mFreq + time * mSpeed + float(m) * 1.73;
            grad += md * (mAmp * mFreq * cos(mPhase) * microFade);
            mAngle += 2.3999632;
            mFreq *= 1.38;
            mAmp *= 0.72;
            mSpeed *= 1.15;
        }
    }

    float slopeScale = lerp(0.55, 1.02, exp(-dist * 0.0042));
    float3 N = normalize(float3(-grad.x * slopeScale, 1.0, -grad.y * slopeScale));

    float crestHint = saturate(heightAccum * 0.70 + 0.45);
    float foam = smoothstep(0.78, 1.42, steepnessAccum) * exp(-dist * 0.028);
    return float4(N, crestHint * 0.5 + foam * 0.5);
}

// GGX Microfacet Specular NDF for liquid-silver moonglade sparkles
float D_GGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 1e-6);
}

// Pass 2 pixel entry point: branches cleanly on the horizon (dir.y >= 0 vs < 0).
float4 PSMain(VSOut inp) : SV_TARGET {
    float2 uv = inp.uv;
    float3 dir = GetViewRay(uv, uAspect, uHorizonY);
    float3 moonDir = GetMoonDir(uAspect, uHorizonY, uMoonPosX);

    // -----------------------------------------------------------------------
    // SKY HALF: Cached static sky/moon/stars + crisp star twinkle + drifting clouds
    // -----------------------------------------------------------------------
    if (dir.y >= 0.0) {
        // Flip V because VSMain uses uv.y=0 at bottom while D3D11 textures have v=0 at top.
        float4 cached = tSkyCache.Sample(sLinear, float2(uv.x, 1.0 - uv.y));
        float3 col = cached.rgb;

        // Subtle twinkle strictly on star pixels (cached.a is 0 on sky & moon halo -> 100% noise-free!)
        if (cached.a > 0.02) {
            float tw = 0.84 + 0.16 * sin(uTime * 2.4 + hash12(floor(inp.pos.xy * 0.25)) * 62.8);
            col *= lerp(1.0, tw, cached.a * 0.75);
        }

        float3 cloudCol;
        float cloudAlpha;
        EvalMoonlitClouds(dir, moonDir, uTime, uCloudVolume, cloudCol, cloudAlpha);
        col = lerp(col, cloudCol, cloudAlpha);

        return float4(col, 1.0);
    }

    // -----------------------------------------------------------------------
    // OCEAN HALF: Seamless 3D foreground raymarch + 22-octave analytical shading
    // -----------------------------------------------------------------------
    float3 camPos = float3(0.0, 3.8, 0.0);
    float tPlane = -camPos.y / min(dir.y, -0.0004);
    float tHit = min(tPlane, 2400.0);

    // Smoothly faded 3D heightfield raymarch + binary refinement -> zero contour seams!
    float marchFade = smoothstep(130.0, 40.0, tPlane);
    if (marchFade > 0.001) {
        float tMin = max(tPlane * 0.62, 1.5);
        float tMax = min(tPlane * 1.38, 145.0);
        float dt = (tMax - tMin) / 14.0;
        float tCur = tMin;
        float prevT = tMin;
        float prevDiff = 1.0;

        [unroll]
        for (int stepIdx = 0; stepIdx < 14; ++stepIdx) {
            float3 p = camPos + dir * tCur;
            float fadeHere = smoothstep(130.0, 40.0, tCur);
            float h = EvalSwellHeight(p.xz, uTime, fadeHere);
            float diff = p.y - h;
            if (diff <= 0.0) {
                // 3-step binary search refinement for razor-smooth wave crests
                float lo = prevT;
                float hi = tCur;
                [unroll]
                for (int b = 0; b < 3; ++b) {
                    float mid = 0.5 * (lo + hi);
                    float3 pm = camPos + dir * mid;
                    float hm = EvalSwellHeight(pm.xz, uTime, smoothstep(130.0, 40.0, mid));
                    if (pm.y - hm <= 0.0) hi = mid;
                    else lo = mid;
                }
                tHit = 0.5 * (lo + hi);
                break;
            }
            prevT = tCur;
            prevDiff = diff;
            tCur += dt;
        }
    }

    float3 hitPos = camPos + dir * tHit;
    float dist = tHit;

    float4 surf = EvalOceanSurface(hitPos.xz, uTime, dist);
    float3 N = surf.xyz;
    float crestFactor = saturate(surf.w * 2.0);
    float foamFactor  = saturate((surf.w - 0.5) * 2.0);

    float3 V = -dir;
    float NdotV = saturate(dot(N, V));

    // Physical water Schlick Fresnel (F0 = 0.02)
    float fresnel = 0.02 + 0.98 * pow(max(1.0 - NdotV, 0.0), 5.0);

    // Reflected ray above horizon
    float3 R = reflect(dir, N);
    R.y = max(R.y, 0.003);
    R = normalize(R);

    // Reflected deep night sky + reflected drifting clouds
    float3 reflSky = EvalBaseNightSky(R, moonDir);
    float3 reflCloudCol;
    float reflCloudAlpha;
    EvalMoonlitClouds(R, moonDir, uTime, uCloudVolume, reflCloudCol, reflCloudAlpha);
    reflSky = lerp(reflSky, reflCloudCol, reflCloudAlpha * 0.85);

    // Deep midnight ocean troughs + subtle backlit deep-teal wave-crest scatter
    float3 deepWaterCol = float3(0.0005, 0.0018, 0.0050);
    float3 scatterCol   = float3(0.0040, 0.0175, 0.0320);
    float backScatter   = pow(saturate(dot(V, -moonDir + N * 0.50)), 3.2) * crestFactor;
    float3 waterBody    = deepWaterCol + scatterCol * (0.14 * crestFactor + 0.72 * backScatter);

    // Combine deep sea body & mirror-like night-sky reflection
    float3 col = lerp(waterBody, reflSky, saturate(fresnel * 0.95));

    // Dual-lobe GGX Lunar Specular ("Moonglade" molten-silver glitter path)
    float3 H = normalize(moonDir + V);
    float NdotH = saturate(dot(N, H));
    float NdotL = saturate(dot(N, moonDir));

    float roughSharp = lerp(0.026, 0.068, saturate(dist / 260.0));
    float roughBroad = lerp(0.115, 0.195, saturate(dist / 300.0));

    float specSharp = D_GGX(NdotH, roughSharp) * NdotL * (0.04 + 0.96 * fresnel);
    float specBroad = D_GGX(NdotH, roughBroad) * NdotL * (0.04 + 0.96 * fresnel);

    // Crisp silvery-blue moonlight glints dancing across dark ocean swells (scales with moon brightness)
    float mb = max(uMoonBrightness, 0.25);
    float3 moonSpecCol = float3(0.84, 0.91, 1.02) * mb;
    col += moonSpecCol * (specSharp * 0.115 + specBroad * 0.165);

    // Very delicate moonlit foam sheen only on steepest foreground peaks
    float foamNoise = valueNoise2D(hitPos.xz * 2.4 + float2(uTime * 0.24, -uTime * 0.36));
    float foamMask = foamFactor * smoothstep(0.50, 0.84, foamNoise) * 0.16;
    col = lerp(col, float3(0.10, 0.16, 0.25), foamMask);

    // Subtle atmospheric horizon mist seamlessly uniting far sea with the dark night sky
    float fogFactor = 1.0 - exp(-dist * 0.0021);
    float3 horizonFogCol = EvalBaseNightSky(normalize(float3(dir.x, 0.002, dir.z)), moonDir);
    col = lerp(col, horizonFogCol, saturate(fogFactor));

    float horzSoft = smoothstep(-0.0030, 0.0, dir.y);
    col = lerp(col, horizonFogCol, horzSoft * 0.65);

    return float4(col, 1.0);
}

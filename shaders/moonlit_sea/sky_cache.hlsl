// sky_cache.hlsl (Pass 1 — Cached Static Backdrop)
// Renders the linear HDR night sky, 3D spherical starfield, and NASA LRO full moon
// into an offscreen RGBA16F texture. Only re-run on startup, resize, shader reload,
// or when the user changes Stars, Moon Position, or Moon Brightness.
// Alpha channel stores pure star intensity so Pass 2 can twinkle stars without
// adding noise to the moon halo.

#include "common.hlsli"

Texture2D<float4> tMoonAlbedo : register(t0);
SamplerState      sLinear     : register(s0);

// Sub-pixel anti-aliased circular stars in 3D spherical direction space (zero square artifacts)
float3 EvalStarLayer(float3 dir, float gridScale, float densityThreshold, float pixelAngSize, float seedOffset) {
    float elev = asin(saturate(dir.y));
    float azim = atan2(dir.x, dir.z);

    // Scale azimuth cell width by cos(latitude) so star cells stay roughly square
    // near the zenith rather than pinching toward the pole.
    float latBand = floor(elev * gridScale / (PI * 0.5) * 0.5 + 0.5);
    float bandRadius = max(cos((latBand + 0.5) / max(gridScale * 0.3183, 1.0)), 0.18);

    float2 p = float2(azim * bandRadius, elev) * gridScale;
    float2 cell = floor(p);
    float2 f = frac(p);

    float3 accum = float3(0.0, 0.0, 0.0);

    [unroll]
    for (int oy = -1; oy <= 1; ++oy) {
        [unroll]
        for (int ox = -1; ox <= 1; ++ox) {
            float2 c = cell + float2(ox, oy);
            float2 rnd = hash22(c + seedOffset);
            float prob = hash12(c * 1.37 + seedOffset + 19.1);
            if (prob > densityThreshold) {
                float2 starPos = float2(ox, oy) + lerp(0.22, 0.78, rnd);
                float2 d = f - starPos;
                float distGrid = length(d);

                float cellWindow = smoothstep(1.15, 0.25, distGrid);
                if (cellWindow <= 0.0001) continue;

                float distAng = distGrid / gridScale;
                float mag = max((prob - densityThreshold) / max(1.0 - densityThreshold, 1e-4), 0.0);
                float brightness = pow(mag, 3.0) * 1.65 + 0.035;

                float coreRadius = max(pixelAngSize * (0.48 + 0.42 * mag), 0.00032);
                float core = exp(-dot(distAng, distAng) / (coreRadius * coreRadius));
                float halo = exp(-distAng / (coreRadius * 2.6)) * 0.10 * mag * mag * cellWindow;

                float tint = hash12(c * 3.11 + seedOffset + 7.7);
                float3 starCol = lerp(float3(0.72, 0.84, 1.00), float3(1.00, 0.92, 0.80), tint);

                accum += starCol * (core + halo) * brightness * cellWindow;
            }
        }
    }
    return accum;
}

// NASA LRO accurate full moon mapped onto a 3D lunar sphere + artistic atmospheric corona & rim glow
// Uses aspect-corrected screen disc coordinates so the moon stays 100% circular even at 20%/80% on 32:9!
float3 EvalNasaFullMoon(float2 uv, float3 dir, float3 moonDir, float moonAngRad, float pixelAngSize, out float discMask) {
    float focal = GetAdaptiveFocal(uAspect);
    float screenU = 0.5 + clamp(uMoonPosX, -1.0, 1.0) * 0.30;
    float screenV = lerp(0.69, 0.74, smoothstep(0.42, 1.50, uAspect));

    // Aspect-true circular coordinates on screen (eliminates wide-angle rectilinear oval stretch at 32:9 edges)
    float2 discDelta = float2((uv.x - screenU) * uAspect, uv.y - screenV);
    float discRadUV = tan(moonAngRad) * focal;
    float distUV = length(discDelta);

    // Crisp anti-aliased circular edge
    float aaUV = max(1.15 / max(uResolution.y, 1.0), 0.0005);
    discMask = smoothstep(discRadUV + aaUV, discRadUV - aaUV, distUV);

    // Artistic atmospheric lunar corona & misty outer halo
    float mb = max(uMoonBrightness, 0.25);
    float edgeUV = max(distUV - discRadUV, 0.0);
    float rimBloom    = exp(-edgeUV / (discRadUV * 0.16)) * 0.34 * mb;
    float coronaTight = exp(-edgeUV / (discRadUV * 0.65)) * 0.18 * mb;
    float coronaMist  = exp(-edgeUV / (discRadUV * 2.50)) * 0.075 * mb;
    float3 coronaCol  = float3(0.86, 0.91, 1.00) * rimBloom
                      + float3(0.68, 0.80, 0.98) * coronaTight
                      + float3(0.42, 0.60, 0.86) * coronaMist;

    if (discMask <= 0.0001) {
        return coronaCol;
    }

    float2 local = discDelta / max(discRadUV, 1e-5);

    // Gentle artistic parallactic tilt (~6 deg) so it feels organically photographed in the night sky
    float tilt = 0.105;
    float ct = cos(tilt), st = sin(tilt);
    float2 tilted = float2(local.x * ct - local.y * st, local.x * st + local.y * ct);

    float r2 = dot(tilted, tilted);
    float zSphere = sqrt(saturate(1.0 - r2));

    // Exact 3D spherical -> NASA LRO equirectangular UV (u=0.5 is Earth-facing 0 deg prime meridian!)
    float lon = atan2(tilted.x, max(zSphere, 1e-4)); // [-PI/2, +PI/2]
    float lat = asin(clamp(tilted.y, -1.0, 1.0));    // [-PI/2, +PI/2]
    float2 lroUV = float2(0.5 + lon / (2.0 * PI), 0.5 - lat / PI);

    // Sample NASA LRO 2K color map (sRGB -> linear)
    float3 nasaSrgb = tMoonAlbedo.SampleLevel(sLinear, lroUV, 0).rgb;
    float3 nasaLin  = pow(saturate(nasaSrgb), 2.2);

    // Luminance & subtle realistic lunar color preservation (desaturate warm beige slightly toward nocturnal silver)
    float lum = dot(nasaLin, float3(0.2126, 0.7152, 0.0722));

    // Filmic contrast sculpture: makes NASA basalt maria deep & dramatic while Tycho rays gleam bright silver
    float shapedLum = pow(saturate(lum * 1.48), 1.58);
    // Preserve a hint of NASA's real mineral tint (subtle titanium-blue maria vs warm-ivory highlands), graded cool silver
    float3 mineralTint = lerp(float3(1.0, 1.0, 1.0), nasaLin / max(lum, 0.02), 0.28);
    float3 surface = mineralTint * shapedLum * float3(0.95, 0.98, 1.05);

    // Full-moon opposition surge (Lommel-Seeliger backscatter): stays luminous all the way to the limb
    // with a crisp, subtle atmospheric bright-silver rim glow like real night photography!
    float rimGlow = pow(max(1.0 - zSphere, 0.0), 3.2) * 0.26;
    float gentleFalloff = lerp(0.88, 1.02, pow(max(zSphere, 0.0), 0.16));
    surface = surface * gentleFalloff + float3(0.78, 0.86, 0.98) * rimGlow;

    // Very faint atmospheric airglow veil across the moon face so dark maria integrate naturally with the night sky
    float3 airglowVeil = float3(0.030, 0.048, 0.082) * lerp(0.65, 1.15, saturate(mb * 0.7));
    surface = surface * (1.32 * mb) + airglowVeil;

    return surface * discMask + coronaCol * (1.0 - discMask);
}

// Pass 1 pixel entry point: evaluates base sky, 3 star depth layers, and NASA moon.
float4 PSMain(VSOut inp) : SV_TARGET {
    float3 dir = GetViewRay(inp.uv, uAspect, uHorizonY);
    float3 moonDir = GetMoonDir(uAspect, uHorizonY, uMoonPosX);
    float moonRad = GetMoonAngularRadius(uAspect);

    float focal = GetAdaptiveFocal(uAspect);
    float pixelAng = 1.0 / max(uResolution.y * focal, 1.0);

    float3 col = EvalBaseNightSky(dir, moonDir);
    float starMaskOut = 0.0;

    if (dir.y > -0.01) {
        if (uStarAmount > 0.005) {
            float horzExtinction = smoothstep(0.018, 0.24, dir.y);
            float moonWashout = 1.0 - 0.90 * pow(max(dot(dir, moonDir), 0.0), 18.0);
            float starMask = horzExtinction * moonWashout;

            if (starMask > 0.005) {
                // Slider smoothly controls both star density and brightness
                float threshShift = lerp(0.032, -0.028, uStarAmount);
                float gain = smoothstep(0.0, 0.20, uStarAmount) * lerp(0.55, 1.35, uStarAmount);

                float3 stars = float3(0.0, 0.0, 0.0);
                stars += EvalStarLayer(dir, 58.0,  clamp(0.962 + threshShift, 0.88, 0.996), pixelAng, 11.0) * 0.65;
                stars += EvalStarLayer(dir, 125.0, clamp(0.972 + threshShift, 0.90, 0.997), pixelAng, 47.0) * 0.42;
                stars += EvalStarLayer(dir, 240.0, clamp(0.984 + threshShift * 0.7, 0.93, 0.998), pixelAng, 93.0) * 0.24;
                stars *= starMask * gain;
                col += stars;
                starMaskOut = saturate(dot(stars, float3(0.33, 0.33, 0.34)) * 2.5);
            }
        }

        float discMask = 0.0;
        float3 moonCol = EvalNasaFullMoon(inp.uv, dir, moonDir, moonRad, pixelAng, discMask);
        col = lerp(col, float3(0.0, 0.0, 0.0), discMask) + moonCol;
        starMaskOut *= (1.0 - discMask);
    }

    return float4(col, starMaskOut);
}

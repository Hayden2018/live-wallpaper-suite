// post.hlsl
// Half-resolution separable HDR Bloom (BrightPass + Gaussian Blur) and Final
// ACES Filmic Composite with localized Heat Shimmer above the flames, subtle
// atmospheric vignette, and Interleaved Gradient Noise (IGN) dithering.

#include "common.hlsli"

Texture2D<float4> gTexA : register(t0);
Texture2D<float4> gTexB : register(t1);
SamplerState      gSamp : register(s0);

FullscreenVSOut VSPost(uint vid : SV_VertexID) {
    return FullscreenTriangleVS(vid);
}

// -------------------------------------------------------------------------
// Pass 2a: Soft-Knee HDR Bright-Pass Extraction
// -------------------------------------------------------------------------
float4 PSBrightPass(FullscreenVSOut input) : SV_Target {
    // 4-tap box downsample to prevent single-pixel spark aliasing in bloom
    float2 d = gResolution.zw * 0.75;
    float3 c0 = gTexA.SampleLevel(gSamp, input.uv + float2(-d.x, -d.y), 0).rgb;
    float3 c1 = gTexA.SampleLevel(gSamp, input.uv + float2( d.x, -d.y), 0).rgb;
    float3 c2 = gTexA.SampleLevel(gSamp, input.uv + float2(-d.x,  d.y), 0).rgb;
    float3 c3 = gTexA.SampleLevel(gSamp, input.uv + float2( d.x,  d.y), 0).rgb;
    float3 col = 0.25 * (c0 + c1 + c2 + c3);

    float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
    float threshold = 0.78;
    float knee = 0.45;
    float soft = luma - threshold + knee;
    soft = clamp(soft, 0.0, 2.0 * knee);
    soft = (soft * soft) / max(4.0 * knee, 1e-5);
    float contrib = max(soft, luma - threshold) / max(luma, 1e-4);

    // Clamp extreme fireflies while keeping silky warm bloom energy
    float3 bright = col * saturate(contrib);
    bright = min(bright, float3(6.0, 5.0, 4.0));
    return float4(bright, 1.0);
}

// -------------------------------------------------------------------------
// Pass 2b: Hardware-Bilinear 5-Tap Equivalent of 9-Tap Separable Gaussian Blur
// -------------------------------------------------------------------------
float4 PSBlur(FullscreenVSOut input) : SV_Target {
    float2 dir = gPostParams.xy;
    float3 sum = gTexA.SampleLevel(gSamp, input.uv, 0).rgb * 0.22702703;
    float2 off1 = dir * 1.38461538;
    float2 off2 = dir * 3.23076923;
    sum += (gTexA.SampleLevel(gSamp, input.uv + off1, 0).rgb
          + gTexA.SampleLevel(gSamp, input.uv - off1, 0).rgb) * 0.31621621;
    sum += (gTexA.SampleLevel(gSamp, input.uv + off2, 0).rgb
          + gTexA.SampleLevel(gSamp, input.uv - off2, 0).rgb) * 0.07027027;
    return float4(sum, 1.0);
}

// -------------------------------------------------------------------------
// ACES Filmic Tone Mapping (Narkowicz fit with warm highlight retention)
// -------------------------------------------------------------------------
float3 ACESFilm(float3 x) {
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

// -------------------------------------------------------------------------
// Pass 3: Final Composite (Heat Shimmer + Silky Warm Bloom + ACES + IGN Dither)
// -------------------------------------------------------------------------
float4 PSComposite(FullscreenVSOut input) : SV_Target {
    float2 uv = input.uv;
    float time = gEyePosTime.w;

    // Subtle localized heat-shimmer refraction strictly in the hot air column above the campfire
    float2 fireUV = gFireExtra.zw;
    float aspect = gCamRight.w;
    float2 rel = float2((uv.x - fireUV.x) * aspect, fireUV.y - uv.y); // +y is UP above campfire
    float shimmerMask = smoothstep(0.02, 0.12, rel.y) * (1.0 - smoothstep(0.18, 0.42, rel.y))
                      * exp(-(rel.x * rel.x) / (0.012 + max(0.0, rel.y) * 0.055));
    shimmerMask *= gFireJitter.w;

    float2 sampleUV = uv;
    if (shimmerMask > 0.002) {
        float2 nPos = float2(rel.x * 26.0, rel.y * 16.0 - time * 5.2);
        float dx = (Noise2D(nPos) - 0.5) * 2.0;
        float dy = (Noise2D(nPos + float2(13.7, 7.1)) - 0.5) * 2.0;
        sampleUV += float2(dx, dy) * (0.0022 * shimmerMask);
        sampleUV = saturate(sampleUV);
    }

    float3 hdr   = gTexA.SampleLevel(gSamp, sampleUV, 0).rgb;
    float3 bloom = gTexB.SampleLevel(gSamp, uv, 0).rgb;

    // Combine HDR scene + silky warm bloom
    float3 col = hdr + bloom * gPostParams.z;

    // Subtle atmospheric warm air-scatter right around the campfire (real night lens glow)
    float2 dFire = float2((uv.x - fireUV.x) * aspect, (uv.y - (fireUV.y - 0.05)));
    float fireGlow = exp(-dot(dFire, dFire) * 6.5) * (0.014 + 0.024 * gSettings.x) * gFireState.w;
    col += FirelightColor() * fireGlow;

    // Gentle cinematic exposure + ACES filmic tone map
    col *= 1.08;
    col = ACESFilm(col);

    // Subtle cool edge vignette (enhances desktop icon legibility around screen margins)
    float2 vPos = uv * 2.0 - 1.0;
    float vig = 1.0 - dot(vPos * float2(0.55, 0.65), vPos * float2(0.55, 0.65)) * 0.24;
    col *= saturate(vig);

    // Gamma encode (sRGB approximation) + Interleaved Gradient Noise dithering (0 banding in dark night sky)
    col = pow(max(col, 0.0), 1.0 / 2.2);
    float dither = (InterleavedGradientNoise(input.pos.xy) - 0.5) / 255.0;
    col = saturate(col + dither);

    return float4(col, 1.0);
}

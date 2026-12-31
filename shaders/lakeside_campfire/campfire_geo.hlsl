// campfire_geo.hlsl
// True 3D Sculpted River Boulders (fire ring + scattered shoreline rocks),
// Deeply Rugged Alligator-Charred Wood Logs, and Domain-Warped Incandescent
// Cracked Charcoal & Ash Ember Bed.
//   matId = 0 -> Weathered granite/basalt river boulder (fire ring & wet shore rocks)
//   matId = 1 -> Rugged alligator-charred firewood log with glowing ember cracks & flaky ash rim
//   matId = 2 -> Domain-warped organic charcoal & glowing ember bed

#include "common.hlsli"

struct GeoVSIn {
    float3 pos   : POSITION;
    float3 norm  : NORMAL;
    float4 data  : TEXCOORD0; // x = matId (0/1/2), y = axial/u, z = radial/v, w = seed
};

struct GeoVSOut {
    float4 clipPos  : SV_Position;
    float3 worldPos : TEXCOORD0;
    float3 worldNrm : TEXCOORD1;
    float4 data     : TEXCOORD2;
};

GeoVSOut VSCampfireGeo(GeoVSIn v) {
    GeoVSOut o;
    o.worldPos = v.pos;
    o.worldNrm = normalize(v.norm);
    o.clipPos  = mul(gViewProj, float4(v.pos, 1.0));
    o.data     = v.data;
    return o;
}

float2 VoronoiCracks(float3 p) {
    float3 n = floor(p);
    float3 f = frac(p);
    float f1 = 8.0;
    float f2 = 8.0;
    [unroll]
    for (int z = -1; z <= 1; ++z) {
        [unroll]
        for (int y = -1; y <= 1; ++y) {
            [unroll]
            for (int x = -1; x <= 1; ++x) {
                float3 g = float3((float)x, (float)y, (float)z);
                float3 o = Hash33(n + g);
                float3 r = g + o - f;
                float d = dot(r, r);
                if (d < f1) { f2 = f1; f1 = d; }
                else if (d < f2) { f2 = d; }
            }
        }
    }
    return float2(sqrt(f1), sqrt(f2) - sqrt(f1));
}

float4 PSCampfireGeo(GeoVSOut input) : SV_Target {
    float time    = gEyePosTime.w;
    float fireInt = gSettings.x;
    float breeze  = gSettings.z;
    int   mood    = (int)round(gSettings.w);
    float flicker = gFireState.w;
    float stoke   = gFireExtra.x;

    float3 P = input.worldPos;
    float3 N = normalize(input.worldNrm);
    float3 V = normalize(gEyePosTime.xyz - P);
    int matId = (int)round(input.data.x);
    float seed = input.data.w;

    float3 fireCore = gFireState.xyz + float3(0.0, 0.44, 0.0) + gFireJitter.xyz * 0.65;
    float3 toFire = fireCore - P;
    float distFire = length(toFire);
    float3 L = toFire / max(distFire, 1e-4);

    float firePower = (0.30 + 1.58 * fireInt) * flicker;
    float3 fCol = FirelightColor();

    float3 skyAmb = (mood == 1) ? float3(0.040, 0.062, 0.105)
                  : ((mood == 2) ? float3(0.020, 0.046, 0.052) : float3(0.016, 0.028, 0.052));

    // =====================================================================
    // MATERIAL 0: Weathered Alpine Basalt / Granite River Boulders
    // =====================================================================
    if (matId == 0) {
        // Geological rock strata + crisp multi-scale fracture bump normals
        float strata = Fbm3D(float3(P.x * 5.5, P.y * 16.0, P.z * 5.5) + seed * 6.3, 4);
        float n1 = Fbm3D(P * 8.5 + seed * 7.1, 4);
        float n2 = Noise3D(P * 28.0 + seed * 3.3);
        float n3 = Noise3D(P * 68.0 + seed * 9.1);
        float crack = abs(Fbm3D(P * 12.5 + seed * 2.7, 3) - 0.5);

        float3 bumpA = float3(
            Fbm3D(P * 14.0 + float3(0.04, 0, 0), 3) - Fbm3D(P * 14.0 - float3(0.04, 0, 0), 3),
            Fbm3D(P * 14.0 + float3(0, 0.04, 0), 3) - Fbm3D(P * 14.0 - float3(0, 0.04, 0), 3),
            Fbm3D(P * 14.0 + float3(0, 0, 0.04), 3) - Fbm3D(P * 14.0 - float3(0, 0, 0.04), 3)
        );
        float3 bumpB = float3(
            Noise3D(P * 38.0 + float3(0.02, 0, 0)) - Noise3D(P * 38.0 - float3(0.02, 0, 0)),
            Noise3D(P * 38.0 + float3(0, 0.02, 0)) - Noise3D(P * 38.0 - float3(0, 0.02, 0)),
            Noise3D(P * 38.0 + float3(0, 0, 0.02)) - Noise3D(P * 38.0 - float3(0, 0, 0.02))
        );
        N = normalize(N - bumpA * 1.10 - bumpB * 0.48);

        float3 rockDark  = float3(0.018, 0.021, 0.028);
        float3 rockLight = float3(0.068, 0.062, 0.056);
        float3 albedo = lerp(rockDark, rockLight, saturate(n1 * 0.55 + strata * 0.30 + n2 * 0.22));
        albedo *= (0.55 + 0.45 * smoothstep(0.018, 0.14, crack));

        // Wet gloss on scattered shoreline stones close to the lake water level (y < 0.14)
        float dShore = P.z - ShoreEdgeZ(P.x);
        float wetRock = (1.0 - smoothstep(0.0, 0.16, P.y)) * (1.0 - smoothstep(-0.2, 0.65, dShore));
        albedo *= lerp(1.0, 0.38, wetRock);

        // Fire-soot blackening on inner faces of fire-ring boulders
        float facingFire = saturate(dot(N, L));
        float nearRing = smoothstep(2.0, 1.0, distFire);
        float soot = facingFire * smoothstep(0.48, 0.12, P.y - gFireState.y) * nearRing;
        albedo *= lerp(1.0, 0.24, soot * 0.85);

        float groundAO = smoothstep(0.0, 0.22, P.y - ShoreHeight(P.xz) + 0.06);
        float3 col = albedo * skyAmb * (0.28 + 0.72 * saturate(N.y * 0.6 + 0.4)) * (0.32 + 0.68 * groundAO);

        // Direct moonlight catchlight on outer faces in Moonlit mode
        if (mood == 1 && gMoonDir.w > 0.5) {
            float3 mL = normalize(gMoonDir.xyz);
            float mNdl = saturate(dot(N, mL));
            float3 mH = normalize(mL + V);
            float mSpec = pow(saturate(dot(N, mH)), lerp(32.0, 140.0, wetRock)) * lerp(0.06, 0.55, wetRock);
            col += (albedo * mNdl * 0.55 + mSpec) * float3(0.60, 0.76, 1.00) * (0.4 + 0.6 * groundAO);
        }

        // Dramatic flickering warm firelight on inner rock facets
        float sharpNdl = saturate(dot(N, L) * 0.94 + 0.06);
        float atten = 1.0 / (0.40 + distFire * distFire * 1.18);
        col += albedo * fCol * sharpNdl * atten * firePower * 2.95;

        // Warm rim grazing glow along chiseled rock edges facing the fire
        float rim = pow(1.0 - saturate(dot(N, V)), 3.2) * saturate(dot(N, L) + 0.22);
        col += fCol * rim * atten * firePower * 0.36;

        // Crisp mineral-fleck & wet-rock specular highlights
        float3 H = normalize(L + V);
        float specPow = lerp(52.0, 160.0, wetRock);
        float spec = pow(saturate(dot(N, H)), specPow) * lerp(0.05 + 0.20 * n3, 0.75, wetRock);
        col += fCol * spec * atten * firePower * 1.35;

        // Cool starlight rim on dark outer stone backs
        float outerRim = pow(1.0 - saturate(dot(N, V)), 3.6) * saturate(N.y + 0.25) * (1.0 - facingFire * 0.75);
        col += skyAmb * outerRim * 1.05;

        return float4(col, 1.0);
    }

    // =====================================================================
    // MATERIAL 1: Deeply Rugged Alligator-Charred Split Firewood Logs
    // =====================================================================
    if (matId == 1) {
        float radial = input.data.z;

        // High-relief alligator-char block cracking + split wood grain
        float barkGrain = Fbm3D(P * 14.0 + seed * 5.0, 3);
        float barkGroove = sin(radial * 26.0 + barkGrain * 7.5) * 0.5 + 0.5;
        float3 wLog = float3(
            Fbm3D(P * 8.0 + seed * 2.3, 2) - 0.5,
            Fbm3D(P * 8.0 + seed * 6.1, 2) - 0.5,
            Fbm3D(P * 8.0 + seed * 9.7, 2) - 0.5
        );
        float2 charBlock = VoronoiCracks(P * 26.0 + wLog * 1.35 + seed * 3.7);
        float2 microChar = VoronoiCracks(P * 52.0 - wLog * 0.90 + seed * 1.9);

        // Strong normal perturbation along bark ridges & charred alligator-scale fissures
        float crackEdge = 1.0 - smoothstep(0.01, 0.14, charBlock.y);
        float3 barkBump = float3(
            Noise3D(P * 32.0 + float3(0.02, 0, 0)) - Noise3D(P * 32.0 - float3(0.02, 0, 0)),
            Noise3D(P * 32.0 + float3(0, 0.02, 0)) - Noise3D(P * 32.0 - float3(0, 0.02, 0)),
            Noise3D(P * 32.0 + float3(0, 0, 0.02)) - Noise3D(P * 32.0 - float3(0, 0, 0.02))
        );
        N = normalize(N - barkBump * (0.72 + 0.45 * crackEdge));

        float rCenter = length(P.xz - gFireState.xz);
        float hAboveCoal = max(0.0, P.y - gFireState.y);
        float charZone = smoothstep(0.96, 0.24, rCenter) * smoothstep(0.76, 0.05, hAboveCoal);

        // Deep dark weathered bark -> velvety matte black alligator-char plates
        float3 rawBark  = lerp(float3(0.016, 0.010, 0.006), float3(0.036, 0.022, 0.013), barkGroove);
        float3 charBark = float3(0.0032, 0.0028, 0.0030) * (0.55 + 0.65 * barkGrain);
        float3 albedo   = lerp(rawBark, charBark, saturate(charZone * 1.65));

        // Crisp flaky pale wood-ash rim right along the burning char-plate edges!
        float ashRim = smoothstep(0.12, 0.34, charBlock.y) * smoothstep(0.52, 0.22, charBlock.y)
                     * smoothstep(0.56, 0.86, barkGrain) * charZone * saturate(N.y * 0.7 + 0.35);
        albedo = lerp(albedo, float3(0.072, 0.066, 0.064), ashRim * 0.44);

        // Non-wrapped directional firelight keeps front log silhouettes dark, crisp & sculptural
        float3 col = albedo * skyAmb * 0.32;
        float ndl = saturate(dot(N, L));
        float atten = 1.0 / (0.42 + distFire * distFire * 1.80);
        col += albedo * fCol * ndl * atten * firePower * 1.75;

        // Subtle crisp glossy carbon sheen on hot charred facets catching flame light
        float3 H = normalize(L + V);
        float charSpec = pow(saturate(dot(N, H)), 42.0) * charZone * (1.0 - crackEdge) * 0.12;
        col += fCol * charSpec * atten * firePower;

        // Fiery silhouette rim glow outlining charred logs against the roaring flames behind them
        float rim = pow(1.0 - saturate(dot(N, V)), 3.5) * smoothstep(1.02, 0.16, rCenter) * (0.34 + 0.66 * barkGroove);
        col += fCol * rim * firePower * 0.42;

        // Intensely glowing crimson-orange alligator-char ember veins on burning undersides & inner faces
        float burnZone = smoothstep(0.74, 0.14, rCenter) * smoothstep(0.54, 0.03, hAboveCoal);
        float underside = saturate(-N.y * 0.80 + 0.32) * 0.72 + saturate(dot(N, L)) * 0.50;
        float mainVein  = 1.0 - smoothstep(0.010, 0.125, charBlock.y);
        float subVein   = (1.0 - smoothstep(0.008, 0.095, microChar.y)) * 0.48;
        float breezeWave = 0.58 + 0.42 * sin(time * (2.2 + 2.8 * breeze) + P.x * 5.2 - P.z * 3.8 + seed * 10.0);
        float emberHeat = burnZone * underside * (mainVein + subVein) * breezeWave * (0.52 + 0.88 * fireInt + stoke * 0.95);
        float3 emberCol = BlackbodyFireColor(saturate(emberHeat * 0.68));
        col += emberCol * pow(saturate(emberHeat), 1.35) * 4.2;

        return float4(col, 1.0);
    }

    // =====================================================================
    // MATERIAL 2: Domain-Warped Organic Glowing Charcoal & Ash Ember Bed
    // =====================================================================
    {
        float rCenter = length(P.xz - gFireState.xz);
        float radialMask = 1.0 - smoothstep(0.20, 0.88, rCenter);

        float3 wOff = float3(
            Fbm3D(P * 5.8 + float3(1.1, 0.4, 2.3), 3) - 0.5,
            Fbm3D(P * 5.8 + float3(4.7, 2.1, -1.9), 3) - 0.5,
            Fbm3D(P * 5.8 + float3(-2.6, 3.8, 5.2), 3) - 0.5
        );
        float2 v1 = VoronoiCracks(P * 13.5 + wOff * 2.2);
        float2 v2 = VoronoiCracks(P * 28.0 - wOff * 1.6);

        float pocketNoise = Fbm3D(P * 4.2 + float3(0.0, 1.7, 3.3), 4);
        float hotPocket   = smoothstep(0.36, 0.74, pocketNoise);

        float coalChunk  = smoothstep(0.04, 0.22, v1.y);
        float deepCrack  = (1.0 - smoothstep(0.008, 0.115, v1.y)) * (0.45 + 0.55 * hotPocket);
        float microCrack = (1.0 - smoothstep(0.005, 0.085, v2.y)) * 0.48 * hotPocket;

        float2 windFlow = P.xz * 2.8 - float2(gFireExtra.y * 1.4, 0.5) * time * (0.65 + 1.45 * breeze);
        float gustWave = Fbm2D(windFlow, 3);
        float pulse = 0.52 + 0.58 * gustWave + 0.18 * sin(time * 2.8 + rCenter * 5.0);

        float heat = radialMask * (0.06 * hotPocket + 0.94 * deepCrack + 0.44 * microCrack) * pulse
                   * (0.44 + 0.78 * fireInt + stoke * 0.95);
        heat += exp(-rCenter * rCenter * 5.5) * (0.18 + 0.68 * deepCrack) * hotPocket * (0.45 + 0.55 * fireInt + stoke * 0.75);

        float ashTex = Fbm3D(P * 15.0, 3);
        float3 coalAlbedo = lerp(float3(0.006, 0.005, 0.005), float3(0.042, 0.038, 0.037), coalChunk * ashTex);
        float3 col = coalAlbedo * (skyAmb * 0.28 + fCol * firePower * 0.60);

        float3 glowCol = BlackbodyFireColor(saturate(heat * 0.66));
        col += glowCol * pow(saturate(heat), 1.38) * 3.5;

        return float4(col, 1.0);
    }
}

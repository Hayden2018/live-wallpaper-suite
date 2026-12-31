// planet.hlsl
// 100% procedural 3D spherical shader for all 8 planets + Earth's Moon:
//   0: Mercury  1: Venus   2: Earth (continents, clouds, ocean glint, atmosphere, night city lights)
//   3: Moon     4: Mars    5: Jupiter (turbulent bands + Great Red Spot)
//   6: Saturn (banded gas giant + analytical ring shadow!)
//   7: Uranus   8: Neptune
// Physically lit from the Sun at (0,0,0) with ~5% deep-space starlight ambient fill.

#include "common.hlsli"

struct VSIn {
    float3 pos  : POSITION;
    float3 norm : NORMAL;
};

struct PSIn {
    float4 svPos : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 norm  : TEXCOORD1;
    float3 local : TEXCOORD2;
};

PSIn VSMain(VSIn inp) {
    PSIn o;
    float4 wPos = mul(g_model, float4(inp.pos, 1.0));
    o.world = wPos.xyz;
    o.norm  = normalize(mul((float3x3)g_model, inp.norm));
    o.local = normalize(inp.pos);
    o.svPos = mul(g_vp, wPos);
    return o;
}

// Analytical ring shadow projected onto Saturn's globe from sunlight along L
float EvalSaturnRingShadow(float3 worldPos, float3 sunDir, float3 planetCenter, float3 ringNormal, float rInner, float rOuter) {
    float denom = dot(sunDir, ringNormal);
    if (abs(denom) < 1e-4) return 1.0;
    float t = dot(planetCenter - worldPos, ringNormal) / denom;
    if (t <= 0.0) return 1.0; // Ring plane is behind surface relative to Sun
    float3 hit = worldPos + sunDir * t;
    float rad = length(hit - planetCenter);
    if (rad < rInner || rad > rOuter) return 1.0;
    float u = (rad - rInner) / max(0.01, rOuter - rInner);
    // Cassini Division lets sunlight stream cleanly through!
    float cassini = smoothstep(0.56, 0.59, u) * (1.0 - smoothstep(0.64, 0.67, u));
    float density = (0.35 + 0.55 * smoothstep(0.08, 0.25, u) * (1.0 - smoothstep(0.88, 1.0, u))) * (1.0 - cassini * 0.85);
    return 1.0 - density * 0.72;
}

float4 PSMain(PSIn inp) : SV_TARGET {
    float3 N = normalize(inp.norm);
    float3 V = normalize(g_eyePosTime.xyz - inp.world);
    float3 L = normalize(-inp.world); // Sun sits at (0, 0, 0)!
    float3 p = normalize(inp.local);

    int id = (int)(g_planetInfo.x + 0.5);
    float timeSec = g_planetInfo.z;

    float ndlRaw = dot(N, L);
    float ndl = max(0.0, ndlRaw);
    float ndv = max(0.0, dot(N, V));
    // Soft twilight terminator wrap for atmospheric planets
    float dayMask = smoothstep(-0.10, 0.16, ndlRaw);

    float3 albedo = float3(0.5, 0.5, 0.5);
    float3 atmoCol = 0.0;
    float atmoStrength = 0.0;
    float specPower = 24.0;
    float specStrength = 0.04;
    float3 nightEmissive = 0.0;

    if (id == 0) {
        // MERCURY: cratered dark basalt/slate regolith + bright ray ejecta
        float f1 = fbm3D(p * 3.8 + 1.2);
        float f2 = fbm3D(p * 11.5 - 3.4);
        float crater = pow(abs(noise3D(p * 18.0) - 0.5) * 2.0, 0.55);
        albedo = lerp(float3(0.24, 0.23, 0.22), float3(0.56, 0.54, 0.50), f1 * 0.65 + f2 * 0.35);
        albedo *= (0.76 + 0.34 * crater);
    } else if (id == 1) {
        // VENUS: thick swirling creamy-golden sulfuric cloud bands
        float warp = fbm3D(p * 3.2 + float3(0.0, timeSec * 0.015, 0.0));
        float band = 0.5 + 0.5 * sin(p.y * 11.0 + warp * 4.8);
        float swirl = fbm3D(float3(p.x * 3.0, p.y * 7.0 + warp * 2.5, p.z * 3.0));
        albedo = lerp(float3(0.76, 0.56, 0.28), float3(0.97, 0.88, 0.66), band * 0.55 + swirl * 0.45);
        atmoCol = float3(1.00, 0.82, 0.48);
        atmoStrength = 0.55;
    } else if (id == 2) {
        // EARTH: rich 3D continents, deep oceans, ocean specular glint, swirling clouds, blue rim, nightside city lights!
        float cont = fbm3D(p * 2.65 + float3(1.7, -0.8, 2.3));
        float detail = fbm3D(p * 8.5 - float3(3.1, 2.2, -1.4));
        float elev = cont + (detail - 0.5) * 0.26;
        float landMask = smoothstep(0.505, 0.535, elev);
        float lat = abs(p.y);

        // Deep to coastal sapphire ocean
        float shelf = smoothstep(0.42, 0.51, elev);
        float3 oceanCol = lerp(float3(0.03, 0.13, 0.34), float3(0.06, 0.32, 0.48), shelf);

        // Biomes: lush forest -> dry warm desert -> high alpine rock -> polar ice caps
        float arid = fbm3D_3(p * 4.5 + float3(-4.2, 1.5, 6.1)) * (1.0 - smoothstep(0.35, 0.72, lat));
        float3 forest = float3(0.09, 0.27, 0.11);
        float3 desert = float3(0.64, 0.53, 0.34);
        float3 mountain = float3(0.44, 0.42, 0.40);
        float3 landCol = lerp(forest, desert, smoothstep(0.48, 0.72, arid));
        landCol = lerp(landCol, mountain, smoothstep(0.66, 0.82, elev));

        float ice = smoothstep(0.79, 0.89, lat + (detail - 0.5) * 0.14);
        albedo = lerp(oceanCol, landCol, landMask);
        albedo = lerp(albedo, float3(0.92, 0.95, 0.98), ice);

        // Independent slowly drifting swirling cloud deck
        float ca = timeSec * 0.045;
        float3 pc = float3(p.x * cos(ca) - p.z * sin(ca), p.y, p.x * sin(ca) + p.z * cos(ca));
        float cWarp = fbm3D_3(pc * 3.0 + float3(5.2, 1.1, -3.7));
        float clouds = smoothstep(0.48, 0.74, fbm3D(pc * 4.6 + cWarp * 1.4));
        albedo = lerp(albedo, float3(0.96, 0.97, 0.99), clouds * 0.82);

        // Crisp solar specular reflection exclusively over cloudless ocean!
        specPower = 48.0;
        specStrength = (1.0 - landMask) * (1.0 - ice) * (1.0 - clouds * 0.85) * 0.62;

        // Blue Rayleigh atmospheric scatter rim
        atmoCol = float3(0.24, 0.58, 1.15);
        atmoStrength = 0.85;

        // Warm golden city lights twinkling strictly on temperate nightside land!
        float nightSide = smoothstep(0.06, -0.18, ndlRaw);
        float cityCluster = fbm3D(p * 12.0 + float3(2.2, -1.7, 4.1));
        float citySpark = pow(saturate(noise3D(p * 42.0) * cityCluster * 1.85), 5.0);
        float temperate = (1.0 - smoothstep(0.55, 0.78, lat)) * landMask * (1.0 - clouds * 0.75);
        nightEmissive = float3(1.15, 0.82, 0.42) * citySpark * temperate * nightSide * 1.45;
    } else if (id == 3) {
        // EARTH'S MOON: dark basaltic maria + cratered pale highland regolith
        float maria = smoothstep(0.42, 0.60, fbm3D(p * 2.5 + float3(3.2, -1.4, 2.7)));
        float rego = fbm3D(p * 10.0 - 2.1);
        float craters = pow(abs(noise3D(p * 20.0) - 0.5) * 2.0, 0.6);
        albedo = lerp(float3(0.64, 0.63, 0.60), float3(0.26, 0.27, 0.29), maria * 0.78);
        albedo *= (0.80 + 0.34 * rego) * (0.82 + 0.24 * craters);
    } else if (id == 4) {
        // MARS: rusty iron-oxide deserts, dark basaltic basins, bright polar ice caps, thin dusty rim
        float f1 = fbm3D(p * 3.4 + float3(-2.1, 0.7, 3.8));
        float f2 = fbm3D(p * 11.0 + 4.5);
        float darkBasin = smoothstep(0.54, 0.72, f1);
        albedo = lerp(float3(0.76, 0.34, 0.16), float3(0.36, 0.18, 0.12), darkBasin * 0.72);
        albedo *= (0.82 + 0.34 * f2);
        float polarIce = smoothstep(0.84, 0.92, abs(p.y) + (f2 - 0.5) * 0.10);
        albedo = lerp(albedo, float3(0.92, 0.90, 0.88), polarIce);
        atmoCol = float3(0.95, 0.52, 0.32);
        atmoStrength = 0.32;
    } else if (id == 5) {
        // JUPITER: multi-zone turbulent cloud belts + iconic oval Great Red Spot!
        float turb = fbm3D(float3(p.x * 3.5, p.y * 8.0, p.z * 3.5) + float3(0.0, 1.4, 0.0));
        float fineTurb = fbm3D(float3(p.x * 8.0, p.y * 16.0, p.z * 8.0) + turb * 1.2);
        float yWarp = p.y + (turb - 0.5) * 0.13 + (fineTurb - 0.5) * 0.04;

        float b1 = sin(yWarp * 19.0);
        float b2 = cos(yWarp * 33.0 + 0.8);
        float3 cCream = float3(0.92, 0.86, 0.74);
        float3 cOchre = float3(0.78, 0.54, 0.32);
        float3 cRust  = float3(0.62, 0.31, 0.19);
        float3 cSlate = float3(0.46, 0.44, 0.42);

        albedo = lerp(cCream, cOchre, smoothstep(-0.3, 0.5, b1));
        albedo = lerp(albedo, cRust,  smoothstep(0.35, 0.88, b1 * b2 + 0.25) * 0.65);
        albedo = lerp(albedo, cSlate, smoothstep(0.68, 0.94, abs(p.y)) * 0.65);
        albedo *= (0.88 + 0.22 * fineTurb);

        // Iconic oval Great Red Spot in southern tropical belt
        float3 spotCenter = normalize(float3(0.84, -0.34, 0.42));
        float3 dSpot = p - spotCenter;
        float spotDist = length(float3(dSpot.x * 0.75, dSpot.y * 1.65, dSpot.z * 0.75));
        float spotMask = 1.0 - smoothstep(0.11, 0.21, spotDist);
        float swirlRing = 0.5 + 0.5 * sin(spotDist * 38.0 + fineTurb * 5.0);
        albedo = lerp(albedo, lerp(float3(0.74, 0.23, 0.12), float3(0.94, 0.52, 0.30), swirlRing * 0.55), spotMask * 0.88);

        atmoCol = float3(0.95, 0.80, 0.60);
        atmoStrength = 0.28;
    } else if (id == 6) {
        // SATURN: smooth pale golden-champagne atmospheric belts
        float turb = fbm3D_3(float3(p.x * 2.5, p.y * 7.5, p.z * 2.5));
        float yW = p.y + (turb - 0.5) * 0.055;
        float b1 = 0.5 + 0.5 * sin(yW * 16.0);
        float b2 = 0.5 + 0.5 * cos(yW * 28.0 + 1.1);
        albedo = lerp(float3(0.76, 0.66, 0.47), float3(0.95, 0.88, 0.70), b1 * 0.65 + b2 * 0.35);
        albedo = lerp(albedo, float3(0.56, 0.53, 0.46), smoothstep(0.72, 0.96, abs(p.y)) * 0.55);
        atmoCol = float3(0.96, 0.86, 0.64);
        atmoStrength = 0.32;
    } else if (id == 7) {
        // URANUS: serene pale aquamarine-cyan ice giant with subtle polar hood
        float band = 0.5 + 0.5 * sin(p.y * 9.0 + fbm3D_3(p * 3.0) * 1.4);
        albedo = lerp(float3(0.52, 0.82, 0.86), float3(0.74, 0.93, 0.95), band * 0.5 + abs(p.y) * 0.35);
        atmoCol = float3(0.62, 0.94, 0.98);
        atmoStrength = 0.52;
    } else {
        // NEPTUNE: deep vivid sapphire-cobalt with wispy bright methane cirrus streaks
        float turb = fbm3D(float3(p.x * 3.0, p.y * 8.5, p.z * 3.0));
        float band = 0.5 + 0.5 * sin(p.y * 14.0 + turb * 2.8);
        albedo = lerp(float3(0.08, 0.22, 0.64), float3(0.20, 0.44, 0.88), band);
        float streak = smoothstep(0.68, 0.82, fbm3D(float3(p.x * 2.5, p.y * 16.0, p.z * 2.5)));
        albedo = lerp(albedo, float3(0.76, 0.88, 1.00), streak * 0.55);
        atmoCol = float3(0.25, 0.54, 1.15);
        atmoStrength = 0.62;
    }

    // Ring shadow cast across Saturn's globe!
    float ringShadow = 1.0;
    if (g_planetInfo.w > 0.5) {
        float3 planetCenter = mul(g_model, float4(0.0, 0.0, 0.0, 1.0)).xyz;
        ringShadow = EvalSaturnRingShadow(inp.world, L, planetCenter, normalize(g_extraA.xyz), g_extraA.w, g_extraB.x);
    }

    // Soft diffuse illumination + ~5% cosmic starlight ambient fill (so dark sides stay faintly legible)
    float diffuse = max(0.0, (ndlRaw + 0.08) / 1.08) * ringShadow;
    float3 H = normalize(L + V);
    float spec = pow(max(0.0, dot(N, H)), specPower) * specStrength * ndl * ringShadow;

    // Atmospheric Fresnel rim illuminated on the sunlit hemisphere
    float fresnel = pow(saturate(1.0 - ndv), 3.2);
    float3 atmoRim = atmoCol * fresnel * atmoStrength * (0.14 + 0.95 * dayMask);

    float3 sunRadiance = float3(1.55, 1.48, 1.38);
    float3 starAmbient = float3(0.048, 0.056, 0.078);

    float3 col = albedo * (starAmbient + sunRadiance * diffuse)
               + sunRadiance * spec
               + atmoRim
               + nightEmissive;

    return float4(col, 1.0);
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
import vtatmosphere;

// ── Nishita single-scattering atmosphere ──
// Ray-sphere intersection. Returns (tNear, tFar), or (-1, -1) when there is no hit.
float2 raySphereIntersect(float3 rayOrigin, float3 rayDir, float3 sphereCenter, float sphereRadius) {
    float3 oc = rayOrigin - sphereCenter;
    float b = dot(oc, rayDir);
    float c = dot(oc, oc) - sphereRadius * sphereRadius;
    float discriminant = b * b - c;
    if (discriminant < 0.0) return float2(-1.0);
    float sqrtD = sqrt(discriminant);
    return float2(-b - sqrtD, -b + sqrtD);
}

// Sky colour for a view direction, ray-marched from the ground or from space. Geometry is
// normalised by the planet radius (float32 cancels at ~1e7 m); density and optical depth stay
// in metres.
float3 nishitaScatter(float3 viewDir) {
    float3  planetCenter = lighting.atmoPlanetCenterAndRadius.xyz;
    float planetR      = lighting.atmoPlanetCenterAndRadius.w;
    float atmoR        = lighting.atmoRadiusAndSunIntensity.x;
    float sunIntensity = lighting.atmoRadiusAndSunIntensity.y;
    float sunDiskCos   = lighting.atmoRadiusAndSunIntensity.z;
    float3  betaR        = lighting.atmoRayleighCoeffAndScale.xyz;
    float hR           = lighting.atmoRayleighCoeffAndScale.w;
    float betaM        = lighting.atmoMieCoeffAndScale.x;
    float hM           = lighting.atmoMieCoeffAndScale.y;
    float g            = lighting.atmoMieCoeffAndScale.z;
    float3  sunDir       = normalize(lighting.atmoSunDirection.xyz);
    float atmoThickness = atmoR - planetR;

    float invR = 1.0 / planetR;
    float3  rayOriginN = -planetCenter * invR;   // camera position in planet radii
    float atmoRN     = atmoR * invR;           // ~1.0157

    float2 atmoHit = raySphereIntersect(rayOriginN, viewDir, float3(0.0), atmoRN);
    if (atmoHit.y < 0.0) return float3(0.0);

    float2 planetHit = raySphereIntersect(rayOriginN, viewDir, float3(0.0), 1.0);
    bool hitsGround = planetHit.x > 0.0;

    float tStartN = max(atmoHit.x, 0.0);
    float tEndN = hitsGround ? planetHit.x : atmoHit.y;
    if (tEndN <= tStartN) return float3(0.0);

    // Constant step counts: a dynamic bound (cameraAltitudeAndParams.yz) costs more than it buys.
    const int kPrimarySteps = 32;
    const int kSecondarySteps = 8;
    float segLenN = (tEndN - tStartN) / float(kPrimarySteps);
    float segLenM = segLenN * planetR;

    float3 totalR = float3(0.0);
    float3 totalM = float3(0.0);
    float opticalDepthR = 0.0;
    float opticalDepthM = 0.0;

    for (int i = 0; i < kPrimarySteps; ++i) {
        float3 sampleN = rayOriginN + viewDir * (tStartN + (float(i) + 0.5) * segLenN);
        float altitudeM = clamp((length(sampleN) - 1.0) * planetR, 0.0, atmoThickness);

        float densityR = exp(-altitudeM / hR) * segLenM;
        float densityM = exp(-altitudeM / hM) * segLenM;
        opticalDepthR += densityR;
        opticalDepthM += densityM;

        float2 sunHit = raySphereIntersect(sampleN, sunDir, float3(0.0), atmoRN);
        if (sunHit.y > 0.0) {
            float2 sunPlanetHit = raySphereIntersect(sampleN, sunDir, float3(0.0), 1.0);
            if (sunPlanetHit.x > 0.0) {
                continue;  // in planet shadow
            }

            float sunSegLenN = sunHit.y / float(kSecondarySteps);
            float sunSegLenM = sunSegLenN * planetR;
            float sunOptDepthR = 0.0;
            float sunOptDepthM = 0.0;
            for (int j = 0; j < kSecondarySteps; ++j) {
                float3 sunSampleN = sampleN + sunDir * ((float(j) + 0.5) * sunSegLenN);
                float sunAltM = clamp((length(sunSampleN) - 1.0) * planetR, 0.0, atmoThickness);
                sunOptDepthR += exp(-sunAltM / hR) * sunSegLenM;
                sunOptDepthM += exp(-sunAltM / hM) * sunSegLenM;
            }

            float3 tau = betaR * (opticalDepthR + sunOptDepthR) +
                       betaM * 1.1 * (opticalDepthM + sunOptDepthM);
            float3 attenuation = exp(-tau);

            totalR += densityR * attenuation;
            totalM += densityM * attenuation;
        }
    }

    float cosTheta = dot(viewDir, sunDir);
    float cos2 = cosTheta * cosTheta;

    // Rayleigh phase: 3/(16pi) * (1 + cos^2 theta)
    float phaseR = 3.0 / (16.0 * PI) * (1.0 + cos2);

    // Mie phase: Henyey-Greenstein
    float g2 = g * g;
    float denom = pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-6), 1.5);
    float phaseM = 3.0 / (8.0 * PI) * ((1.0 - g2) * (1.0 + cos2)) /
                   ((2.0 + g2) * denom);

    float3 skyColor = sunIntensity * (phaseR * betaR * totalR + phaseM * betaM * totalM);

    if (cosTheta > sunDiskCos) {
        float3 tauView = betaR * opticalDepthR + betaM * 1.1 * opticalDepthM;
        float3 sunTransmittance = exp(-tauView);
        float sunEdge = smoothstep(sunDiskCos, sunDiskCos + 0.0002, cosTheta);
        skyColor += sunIntensity * sunTransmittance * sunEdge;
    }

    // NaN guard: clamp does not catch NaN.
    if (any(isnan(skyColor)) || any(isinf(skyColor))) {
        return float3(0.0);
    }
    return clamp(skyColor, float3(0.0), float3(100.0));
}

// ── Hillaire atmosphere: reads of the tables HillaireAtmosphere builds ──
// The camera relative to the planet centre, in metres, from the atmosphere block.
float3 hillaireCameraPosition()
{
    const float3 camera = -lighting.atmoPlanetCenterAndRadius.xyz;
    const float planetR = lighting.atmoPlanetCenterAndRadius.w;
    const float r = length(camera);
    return r < planetR + 1.0 ? camera * ((planetR + 1.0) / max(r, 1.0)) : camera;
}

float3 hillaireTransmittance(float r, float mu)
{
    const uint lane = lighting.atmosphereLanes.x;
    const float2 uv = transmittanceUv(lighting.atmoPlanetCenterAndRadius.w, lighting.atmoRadiusAndSunIntensity.x, r, mu);
    return VT_BINDLESS_TEXTURE(lane).SampleLevel(VT_BINDLESS_SAMPLER(lane), uv, 0.0).rgb;
}

// The sky toward `viewDir` from the sky-view table, and the sun's disc through the transmittance.
float3 hillaireSky(float3 viewDir)
{
    const float planetR = lighting.atmoPlanetCenterAndRadius.w;
    const float3 camera = hillaireCameraPosition();
    const float r = length(camera);
    const float3 up = camera / r;
    const float3 sunDir = normalize(lighting.atmoSunDirection.xyz);
    const float mu = dot(viewDir, up);
    // The azimuth away from the sun about the zenith; the sky is symmetric about the sun's vertical.
    const float3 viewH = viewDir - up * mu;
    const float3 sunH = sunDir - up * dot(sunDir, up);
    const float viewLength = length(viewH);
    const float sunLength = length(sunH);
    const float cosAzimuth = viewLength > 1e-5 && sunLength > 1e-5 ? dot(viewH, sunH) / (viewLength * sunLength) : 1.0;
    const uint lane = lighting.atmosphereLanes.y;
    float3 sky = VT_BINDLESS_TEXTURE(lane).SampleLevel(VT_BINDLESS_SAMPLER(lane),
        skyViewUv(planetR, r, mu, cosAzimuth), 0.0).rgb;
    const float cosTheta = dot(viewDir, sunDir);
    const float sunDiskCos = lighting.atmoRadiusAndSunIntensity.z;
    if (cosTheta > sunDiskCos && !rayIntersectsGround(planetR, r, mu)) {
        const float edge = smoothstep(sunDiskCos, sunDiskCos + 0.0002, cosTheta);
        sky += lighting.atmoRadiusAndSunIntensity.y * hillaireTransmittance(r, mu) * edge;
    }
    return max(sky, float3(0.0));
}

// One slice of the aerial volume at a screen uv, clamped to the slice's own texels.
float4 aerialSlice(float2 uv, float slice)
{
    const float2 halfTexel = 0.5 / kAerialLutSize.xy;
    const float2 inside = clamp(uv, halfTexel, 1.0 - halfTexel);
    const uint lane = lighting.atmosphereLanes.z;
    return VT_BINDLESS_TEXTURE(lane).SampleLevel(VT_BINDLESS_SAMPLER(lane),
        float2((slice + inside.x) / kAerialLutSize.z, inside.y), 0.0);
}

// The air between the camera and `worldPos`: rgb the light it scatters toward the camera, a the
// share of the light behind it that gets through.
float4 aerialAir(float3 worldPos)
{
    const float4 clip = mul(float4(worldPos, 1.0), lighting.viewProjection);
    if (clip.w <= 0.0) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const float2 uv = saturate(clip.xy / clip.w * float2(0.5, -0.5) + 0.5);
    // The slices measure the path from where the view ray enters the air.
    const float3 toPoint = worldPos - lighting.cameraPosExposure.xyz;
    const float3 camera = hillaireCameraPosition();
    const float r = length(camera);
    const float top = lighting.atmoRadiusAndSunIntensity.x;
    float entry = 0.0;
    if (r > top) {
        const float mu = dot(camera / r, normalize(toPoint));
        const float discriminant = r * r * (mu * mu - 1.0) + top * top;
        if (discriminant < 0.0 || mu >= 0.0) {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
        entry = -r * mu - sqrt(discriminant);
    }
    const float distance = max(length(toPoint) * lighting.atmosphereAerial.y - entry, 0.0);
    const float last = kAerialLutSize.z - 1.0;
    const float s = aerialSliceCoordinate(distance, lighting.atmosphereAerial.x);
    float4 air;
    if (s < 0.0) {
        // Between the camera (nothing scattered, nothing lost) and the first slice.
        air = lerp(float4(0.0, 0.0, 0.0, 1.0), aerialSlice(uv, 0.0), s + 1.0);
    } else {
        const float clamped = min(s, last);
        const float s0 = floor(clamped);
        air = lerp(aerialSlice(uv, s0), aerialSlice(uv, min(s0 + 1.0, last)), clamped - s0);
    }
    return air;
}

// `color` seen through the air between the camera and `worldPos`.
float3 applyAerialPerspective(float3 color, float3 worldPos)
{
    const float4 air = aerialAir(worldPos);
    return color * air.a + air.rgb;
}

// The BRDF terms live in common-brdf.slang; no local copies.


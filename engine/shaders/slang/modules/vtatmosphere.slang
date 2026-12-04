// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// The Hillaire atmosphere ("A Scalable and Production Ready Sky and Atmosphere Rendering
// Technique", 2020): the medium, the phase functions and how each table is laid out, shared by
// the programs that build the tables (atmosphere-lut) and the forward chunks that read them
// (common-atmosphere). Lengths in metres, positions relative to the planet centre. The table
// sizes are HillaireAtmosphere's constants (hillaireAtmosphere.h): change both.
module vtatmosphere;

public static const float kAtmospherePi = 3.14159265358979;

public static const float2 kTransmittanceLutSize = float2(256.0, 64.0);
public static const float2 kMultiScatteringLutSize = float2(32.0, 32.0);
public static const float2 kSkyViewLutSize = float2(192.0, 108.0);
/// Each slice is kAerialLutSize.xy texels, the slices side by side along x.
public static const float3 kAerialLutSize = float3(32.0, 32.0, 32.0);

/// The medium and the planet, as the atmosphere block and the LUT uniforms carry them.
public struct AtmosphereMedium
{
    public float planetRadius;
    public float atmosphereRadius;
    public float3 rayleighScattering;   // per metre
    public float rayleighScaleHeight;
    public float mieScattering;
    public float mieAbsorption;
    public float mieScaleHeight;
    public float mieAnisotropy;
    public float3 ozoneAbsorption;      // per metre, at the peak
    public float ozoneCentre;           // altitude of the peak
    public float ozoneHalfWidth;        // the tent's half width
};

public struct MediumSample
{
    public float3 scattering;        // Rayleigh and Mie together
    public float3 rayleighScattering;
    public float mieScattering;
    public float3 extinction;
};

public MediumSample sampleMedium(AtmosphereMedium medium, float r)
{
    const float altitude = max(r - medium.planetRadius, 0.0);
    const float rayleighDensity = exp(-altitude / medium.rayleighScaleHeight);
    const float mieDensity = exp(-altitude / medium.mieScaleHeight);
    const float ozoneDensity = max(0.0, 1.0 - abs(altitude - medium.ozoneCentre) / max(medium.ozoneHalfWidth, 1.0));
    MediumSample s;
    s.rayleighScattering = medium.rayleighScattering * rayleighDensity;
    s.mieScattering = medium.mieScattering * mieDensity;
    s.scattering = s.rayleighScattering + s.mieScattering;
    s.extinction = s.scattering + (medium.mieAbsorption * mieDensity) + medium.ozoneAbsorption * ozoneDensity;
    return s;
}

public float rayleighPhase(float cosTheta)
{
    return 3.0 / (16.0 * kAtmospherePi) * (1.0 + cosTheta * cosTheta);
}

/// Cornette-Shanks, as the Nishita sky's.
public float miePhase(float g, float cosTheta)
{
    const float g2 = g * g;
    const float denom = pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-6), 1.5);
    return 3.0 / (8.0 * kAtmospherePi) * ((1.0 - g2) * (1.0 + cosTheta * cosTheta)) / ((2.0 + g2) * denom);
}

/// Distance from radius r along a ray of zenith cosine mu to the sphere of `radius`'s far side
/// (or 0 behind).
public float distanceToSphereFar(float r, float mu, float radius)
{
    const float discriminant = max(r * r * (mu * mu - 1.0) + radius * radius, 0.0);
    return max(-r * mu + sqrt(discriminant), 0.0);
}

/// Distance to the sphere's near side, for a ray that meets it.
public float distanceToSphereNear(float r, float mu, float radius)
{
    const float discriminant = max(r * r * (mu * mu - 1.0) + radius * radius, 0.0);
    return max(-r * mu - sqrt(discriminant), 0.0);
}

public bool rayIntersectsGround(float planetRadius, float r, float mu)
{
    return mu < 0.0 && r * r * (mu * mu - 1.0) + planetRadius * planetRadius >= 0.0;
}

/// [0, 1] to texel centres of an n-texel axis, and back.
public float unitToTexel(float x, float n)
{
    return 0.5 / n + x * (1.0 - 1.0 / n);
}

public float texelToUnit(float u, float n)
{
    return (u - 0.5 / n) / (1.0 - 1.0 / n);
}

/// The transmittance table: the distance to the top over its range at radius r (x) and the
/// height above the ground over the horizon's (y), after Bruneton.
public float2 transmittanceUv(float planetRadius, float atmosphereRadius, float r, float mu)
{
    const float h = sqrt(max(atmosphereRadius * atmosphereRadius - planetRadius * planetRadius, 0.0));
    const float rho = sqrt(max(r * r - planetRadius * planetRadius, 0.0));
    const float d = distanceToSphereFar(r, mu, atmosphereRadius);
    const float dMin = atmosphereRadius - r;
    const float dMax = rho + h;
    const float x = (d - dMin) / max(dMax - dMin, 1e-3);
    const float y = rho / h;
    return float2(unitToTexel(saturate(x), kTransmittanceLutSize.x), unitToTexel(saturate(y), kTransmittanceLutSize.y));
}

/// The (r, mu) of a transmittance texel's uv.
public float2 transmittanceRMu(float planetRadius, float atmosphereRadius, float2 uv)
{
    const float x = texelToUnit(uv.x, kTransmittanceLutSize.x);
    const float y = texelToUnit(uv.y, kTransmittanceLutSize.y);
    const float h = sqrt(max(atmosphereRadius * atmosphereRadius - planetRadius * planetRadius, 0.0));
    const float rho = h * y;
    const float r = sqrt(rho * rho + planetRadius * planetRadius);
    const float dMin = atmosphereRadius - r;
    const float dMax = rho + h;
    const float d = dMin + x * (dMax - dMin);
    const float mu = d <= 0.0 ? 1.0 : (h * h - rho * rho - d * d) / (2.0 * r * d);
    return float2(r, clamp(mu, -1.0, 1.0));
}

/// The multiple scattering table: the sun's zenith cosine (x) and the height (y).
public float2 multiScatteringUv(float planetRadius, float atmosphereRadius, float r, float muSun)
{
    const float x = saturate(0.5 + 0.5 * muSun);
    const float y = saturate((r - planetRadius) / (atmosphereRadius - planetRadius));
    return float2(unitToTexel(x, kMultiScatteringLutSize.x), unitToTexel(y, kMultiScatteringLutSize.y));
}

public float2 multiScatteringRMu(float planetRadius, float atmosphereRadius, float2 uv)
{
    const float x = saturate(texelToUnit(uv.x, kMultiScatteringLutSize.x));
    const float y = saturate(texelToUnit(uv.y, kMultiScatteringLutSize.y));
    return float2(lerp(planetRadius, atmosphereRadius, y), x * 2.0 - 1.0);
}

/// The sky-view table around a viewer at radius r: x the angle about the zenith away from the
/// sun over pi (the sky is symmetric about the sun's vertical), y the zenith angle, compressed
/// toward the horizon on both sides of it (Hillaire's mapping).
public float2 skyViewUv(float planetRadius, float r, float mu, float cosAzimuth)
{
    const float horizonCos = sqrt(max(r * r - planetRadius * planetRadius, 0.0)) / r;
    const float beta = acos(clamp(horizonCos, -1.0, 1.0));
    const float horizonZenith = kAtmospherePi - beta;
    const float zenith = acos(clamp(mu, -1.0, 1.0));
    float v;
    if (zenith < horizonZenith) {
        float c = zenith / horizonZenith;
        c = 1.0 - sqrt(max(1.0 - c, 0.0));
        v = 0.5 * c;
    } else {
        const float c = sqrt(saturate((zenith - horizonZenith) / max(beta, 1e-6)));
        v = 0.5 + 0.5 * c;
    }
    const float u = acos(clamp(cosAzimuth, -1.0, 1.0)) / kAtmospherePi;
    return float2(unitToTexel(u, kSkyViewLutSize.x), unitToTexel(v, kSkyViewLutSize.y));
}

/// (zenith angle, azimuth from the sun) of a sky-view texel.
public float2 skyViewAngles(float planetRadius, float r, float2 uv)
{
    const float u = saturate(texelToUnit(uv.x, kSkyViewLutSize.x));
    const float v = saturate(texelToUnit(uv.y, kSkyViewLutSize.y));
    const float horizonCos = sqrt(max(r * r - planetRadius * planetRadius, 0.0)) / r;
    const float beta = acos(clamp(horizonCos, -1.0, 1.0));
    const float horizonZenith = kAtmospherePi - beta;
    float zenith;
    if (v < 0.5) {
        float c = 1.0 - 2.0 * v;
        c = 1.0 - c * c;
        zenith = horizonZenith * c;
    } else {
        float c = v * 2.0 - 1.0;
        zenith = horizonZenith + beta * c * c;
    }
    return float2(zenith, u * kAtmospherePi);
}

/// The distance slice i of the aerial-perspective volume ends at: depth * ((i + 1) / slices)^2,
/// so the near slices are thin.
public float aerialSliceDistance(float slice, float depth)
{
    const float w = (slice + 1.0) / kAerialLutSize.z;
    return depth * w * w;
}

/// The continuous slice coordinate of a distance: 0 at slice 0's distance, -1 at the camera.
public float aerialSliceCoordinate(float distance, float depth)
{
    return sqrt(max(distance, 0.0) / max(depth, 1e-3)) * kAerialLutSize.z - 1.0;
}

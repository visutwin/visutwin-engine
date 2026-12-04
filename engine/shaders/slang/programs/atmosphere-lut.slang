// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// The tables of the Hillaire atmosphere (HillaireAtmosphere), one quad pass each:
// `transmittance` (RGB transmittance to the top of the atmosphere), `multiscattering` (the
// radiance of every order of scattering above the first, per unit sun illuminance and unit
// scattering, after Hillaire's isotropic approximation), `sky-view` (the in-scattered radiance
// toward every direction from the camera's height) and `aerial` (the radiance in-scattered over,
// and the mean transmittance of, each slice of the camera's frustum, the slices side by side).
// Lengths in metres, positions relative to the planet centre.
//
// @variant transmittance: ATMOSPHERE_TRANSMITTANCE=1
// @variant multiscattering: ATMOSPHERE_MULTISCATTERING=1
// @variant sky-view: ATMOSPHERE_SKY_VIEW=1
// @variant aerial: ATMOSPHERE_AERIAL=1
import vtquad;
import vtatmosphere;
#include "bindings.slang"

struct AtmosphereLutUniforms
{
    float4 radii;        // planet radius, atmosphere radius, sun intensity, multiple scattering factor
    float4 rayleigh;     // scattering rgb (1/m), scale height
    float4 mie;          // scattering, absorption, scale height, anisotropy
    float4 ozone;        // absorption rgb at the peak, the peak's altitude
    float4 ground;       // albedo rgb, the ozone layer's half width
    float4 camera;       // xyz the camera relative to the planet centre (world axes), w unused
    float4 sun;          // xyz toward the sun (world axes), w the aerial volume's depth
    float4x4 rayFromClip;   // the camera's inverse view-projection, for the aerial volume's rays
};
VT_DECLARE_QUAD_UNIFORMS(AtmosphereLutUniforms, u)
VT_DECLARE_QUAD_INPUT0(transmittanceLut)
VT_DECLARE_QUAD_INPUT1(multiScatteringLut)

AtmosphereMedium medium()
{
    AtmosphereMedium m;
    m.planetRadius = u.radii.x;
    m.atmosphereRadius = u.radii.y;
    m.rayleighScattering = u.rayleigh.xyz;
    m.rayleighScaleHeight = u.rayleigh.w;
    m.mieScattering = u.mie.x;
    m.mieAbsorption = u.mie.y;
    m.mieScaleHeight = u.mie.z;
    m.mieAnisotropy = u.mie.w;
    m.ozoneAbsorption = u.ozone.xyz;
    m.ozoneCentre = u.ozone.w;
    m.ozoneHalfWidth = u.ground.w;
    return m;
}

float3 transmittanceToTop(float r, float mu)
{
    const float2 uv = transmittanceUv(u.radii.x, u.radii.y, r, mu);
    return transmittanceLut.SampleLevel(uv, 0.0).rgb;
}

float3 multipleScattering(float r, float muSun)
{
    const float2 uv = multiScatteringUv(u.radii.x, u.radii.y, r, muSun);
    return multiScatteringLut.SampleLevel(uv, 0.0).rgb;
}

struct Segment
{
    float start;
    float end;
    bool ground;
};

// Where a ray from `origin` is inside the atmosphere, ending at the ground when it meets it.
Segment raySegment(float3 origin, float3 dir)
{
    Segment s;
    s.start = 0.0;
    s.end = 0.0;
    s.ground = false;
    const float r = length(origin);
    const float mu = dot(origin / r, dir);
    const float top = u.radii.y;
    if (r > top) {
        const float discriminant = r * r * (mu * mu - 1.0) + top * top;
        if (discriminant < 0.0 || mu >= 0.0) {
            return s;
        }
        s.start = -r * mu - sqrt(discriminant);
    }
    s.ground = rayIntersectsGround(u.radii.x, r, mu);
    s.end = s.ground ? distanceToSphereNear(r, mu, u.radii.x) : distanceToSphereFar(r, mu, top);
    return s;
}

struct Scattered
{
    float3 inscattered;   // per unit sun illuminance
    float3 transmittance;
    float3 multipleAsOne; // the multiple scattering pass's f_ms
};

// In-scattering along `dir` from `origin` over [start, end] (analytic within each step).
// `isotropic`: the multiple scattering pass's integrand, sun light under a uniform phase and no
// multiple scattering term; otherwise Rayleigh and Mie phases plus the multiple scattering table.
Scattered integrate(float3 origin, float3 dir, float3 sunDir, float start, float end, int steps, bool isotropic)
{
    const AtmosphereMedium m = medium();
    const float cosTheta = dot(dir, sunDir);
    const float phaseR = rayleighPhase(cosTheta);
    const float phaseM = miePhase(m.mieAnisotropy, cosTheta);
    const float uniformPhase = 1.0 / (4.0 * kAtmospherePi);
    Scattered result;
    result.inscattered = float3(0.0);
    result.transmittance = float3(1.0);
    result.multipleAsOne = float3(0.0);
    const float span = max(end - start, 0.0);
    if (span <= 0.0) {
        return result;
    }
    const float dt = span / float(steps);
    for (int i = 0; i < steps; ++i) {
        const float t = start + (float(i) + 0.5) * dt;
        const float3 p = origin + dir * t;
        const float r = max(length(p), m.planetRadius);
        const float3 up = p / max(length(p), 1.0);
        const MediumSample s = sampleMedium(m, r);
        const float3 stepTransmittance = exp(-s.extinction * dt);
        const float3 safeExtinction = max(s.extinction, float3(1e-12));
        const float muSun = dot(up, sunDir);
        const float3 sunTransmittance = rayIntersectsGround(m.planetRadius, r, muSun)
            ? float3(0.0) : transmittanceToTop(r, muSun);
        float3 source;
        if (isotropic) {
            source = s.scattering * sunTransmittance * uniformPhase;
            result.multipleAsOne += result.transmittance * (s.scattering - s.scattering * stepTransmittance) /
                safeExtinction;
        } else {
            source = sunTransmittance * (s.rayleighScattering * phaseR + s.mieScattering * phaseM) +
                s.scattering * multipleScattering(r, muSun) * u.radii.w;
        }
        result.inscattered += result.transmittance * (source - source * stepTransmittance) / safeExtinction;
        result.transmittance *= stepTransmittance;
    }
    return result;
}

// The sunlit ground at the segment's end, seen through the segment.
float3 groundRadiance(float3 origin, float3 dir, float3 sunDir, Segment s, float3 transmittance)
{
    const float3 n = normalize(origin + dir * s.end);
    const float muSun = dot(n, sunDir);
    return transmittance * transmittanceToTop(u.radii.x, muSun) * max(muSun, 0.0) * u.ground.rgb / kAtmospherePi;
}

[shader("vertex")]
QuadVarying atmosphereLutVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

[shader("fragment")]
float4 atmosphereLutFragment(QuadVarying input) : SV_Target0
{
    const float planetRadius = u.radii.x;
    const float atmosphereRadius = u.radii.y;
#if defined(ATMOSPHERE_TRANSMITTANCE)
    const float2 rMu = transmittanceRMu(planetRadius, atmosphereRadius, input.uv);
    const AtmosphereMedium m = medium();
    const float end = distanceToSphereFar(rMu.x, rMu.y, atmosphereRadius);
    const int steps = 40;
    const float dt = end / float(steps);
    float3 depth = float3(0.0);
    for (int i = 0; i < steps; ++i) {
        const float t = (float(i) + 0.5) * dt;
        const float r = sqrt(t * t + 2.0 * rMu.x * rMu.y * t + rMu.x * rMu.x);
        depth += sampleMedium(m, r).extinction * dt;
    }
    return float4(exp(-depth), 1.0);
#elif defined(ATMOSPHERE_MULTISCATTERING)
    const float2 rMu = multiScatteringRMu(planetRadius, atmosphereRadius, input.uv);
    const float3 origin = float3(0.0, rMu.x, 0.0);
    const float3 sunDir = float3(sqrt(saturate(1.0 - rMu.y * rMu.y)), rMu.y, 0.0);
    // Every direction of the sphere (a Fibonacci set), each weighted 1/64: the sphere's 4 pi
    // times the isotropic phase's 1 / (4 pi), over the count.
    const int directions = 64;
    float3 secondOrder = float3(0.0);
    float3 multipleAsOne = float3(0.0);
    for (int k = 0; k < directions; ++k) {
        const float z = 1.0 - (2.0 * float(k) + 1.0) / float(directions);
        const float phi = float(k) * 2.39996323;
        const float s = sqrt(max(1.0 - z * z, 0.0));
        const float3 dir = float3(s * cos(phi), z, s * sin(phi));
        const Segment seg = raySegment(origin, dir);
        Scattered sc = integrate(origin, dir, sunDir, seg.start, seg.end, 20, true);
        float3 l = sc.inscattered;
        if (seg.ground) {
            l += groundRadiance(origin, dir, sunDir, seg, sc.transmittance);
        }
        secondOrder += l / float(directions);
        multipleAsOne += sc.multipleAsOne / float(directions);
    }
    return float4(secondOrder / max(1.0 - multipleAsOne, float3(1e-4)), 1.0);
#elif defined(ATMOSPHERE_SKY_VIEW)
    // The camera's sky in a frame of its own: up its zenith, the sun in the xy plane.
    const float r = max(length(u.camera.xyz), planetRadius + 1.0);
    const float muSun = dot(u.camera.xyz / max(length(u.camera.xyz), 1.0), u.sun.xyz);
    const float3 sunDir = float3(sqrt(saturate(1.0 - muSun * muSun)), muSun, 0.0);
    const float2 angles = skyViewAngles(planetRadius, r, input.uv);
    const float3 dir = float3(sin(angles.x) * cos(angles.y), cos(angles.x), sin(angles.x) * sin(angles.y));
    const float3 origin = float3(0.0, r, 0.0);
    const Segment seg = raySegment(origin, dir);
    Scattered sc = integrate(origin, dir, sunDir, seg.start, seg.end, 32, false);
    float3 radiance = sc.inscattered;
    if (seg.ground && seg.end > seg.start) {
        radiance += groundRadiance(origin, dir, sunDir, seg, sc.transmittance);
    }
    return float4(radiance * u.radii.z, 1.0);
#else
    // One froxel of the aerial volume: slice `slice` of the camera ray through this texel's
    // column, from where the ray enters the air to the slice's far distance.
    const float slice = floor(input.uv.x * kAerialLutSize.z);
    const float2 local = float2(frac(input.uv.x * kAerialLutSize.z), input.uv.y);
    const float2 ndc = float2(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0);
    const float4 nearPoint = mul(float4(ndc, -1.0, 1.0), u.rayFromClip);
    const float4 farPoint = mul(float4(ndc, 1.0, 1.0), u.rayFromClip);
    const float3 dir = normalize(farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w);
    float3 origin = u.camera.xyz;
    const float originR = length(origin);
    if (originR < planetRadius + 1.0) {
        origin *= (planetRadius + 1.0) / max(originR, 1.0);
    }
    const float distance = aerialSliceDistance(slice, u.sun.w);
    const float r = length(origin);
    const float mu = dot(origin / r, dir);
    float start = 0.0;
    if (r > atmosphereRadius) {
        const float discriminant = r * r * (mu * mu - 1.0) + atmosphereRadius * atmosphereRadius;
        if (discriminant < 0.0 || mu >= 0.0) {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
        start = -r * mu - sqrt(discriminant);
    }
    // The slices measure the path from where the ray enters the air (the camera, inside it), so a
    // camera in orbit spends none on the empty space below it, and they end at the ground: past it
    // the light is the ground's.
    const float limit = rayIntersectsGround(planetRadius, r, mu) ? distanceToSphereNear(r, mu, planetRadius)
                                                                 : distanceToSphereFar(r, mu, atmosphereRadius);
    const float end = min(start + distance, limit);
    const int steps = 8 + int(slice) / 2;
    Scattered sc = integrate(origin, dir, u.sun.xyz, min(start, end), end, steps, false);
    const float3 t = sc.transmittance;
    return float4(sc.inscattered * u.radii.z, (t.r + t.g + t.b) / 3.0);
#endif
}

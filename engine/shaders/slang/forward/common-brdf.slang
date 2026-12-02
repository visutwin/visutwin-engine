// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// ── BRDF terms ──
//
// Every path takes these terms from here, never a local copy. `roughness` is LINEAR (1 - gloss);
// the distribution squares it twice and the visibility once more, a reproduced upstream quirk.

// GGX normal distribution.
float distributionGGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-7);
}

// Height-correlated Smith VISIBILITY: the 1/(4 NdotL NdotV) is folded in, so callers write
// `D * Vis * F` with no further division.
float getVisibilitySmithGGX(float NdotV, float NdotL, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;          // the distribution's alpha
    float a4 = a2 * a2;        // and the lambda term's, squared once more
    float lambdaV = NdotL * sqrt(NdotV * NdotV * (1.0 - a4) + a4);
    float lambdaL = NdotV * sqrt(NdotL * NdotL * (1.0 - a4) + a4);
    return 0.5 / max(lambdaV + lambdaL, 1e-5);
}

// A light's D * Vis: normalised Blinn-Phong (exponent 2^(11 gloss), scaled by (n + 2) / 8) by
// default, GGX and Smith under `ggx` (VT_FEATURE_GGX_SPECULAR). The IBL terms are unaffected.
float directSpecularLobe(float NdotH, float NdotV, float NdotL, float gloss, bool ggx) {
    if (ggx) {
        const float roughness = 1.0 - gloss;
        return distributionGGX(NdotH, roughness) * getVisibilitySmithGGX(NdotV, NdotL, roughness);
    }
    const float specPow = max(exp2(gloss * 11.0), 0.0001);
    return pow(NdotH, specPow) * (specPow + 2.0) / 8.0;
}

// Gloss-aware Schlick Fresnel: F90 scaled by gloss^2, so a rough dielectric does not rim.
float3 getFresnel(float cosTheta, float gloss, float3 specularity) {
    float f = pow(1.0 - clamp(cosTheta, 0.0, 1.0), 5.0);
    float glossSq = gloss * gloss;
    float specIntensity = max(specularity.r, max(specularity.g, specularity.b));
    return specularity +
        (max(float3(glossSq * specIntensity), specularity) - specularity) * f;
}

// The name the IBL, probe and SSR call sites use.
float3 ssrFresnel(float cosTheta, float gloss, float3 specularity) {
    return getFresnel(cosTheta, gloss, specularity);
}

// Fixed F0 = 0.04 (IOR ~ 1.5), for clear coats.
float getFresnelCC(float cosTheta) {
    return 0.04 + 0.96 * pow(1.0 - clamp(cosTheta, 0.0, 1.0), 5.0);
}


// ── Anisotropic GGX ──
//
// `anisotropy` is the INTENSITY in [0, 1]. alpha = ((1 - gloss)^2)^2, stretched along the
// tangent by intensity SQUARED: one squaring beyond the isotropic alpha, so the highlight narrows
// once anisotropy is on (upstream's formulation, kept).
float2 getAnisotropicAlpha(float gloss, float anisotropy) {
    float r = max((1.0 - gloss) * (1.0 - gloss), 0.001);
    float a = r * r;
    return float2(lerp(a, 1.0, anisotropy * anisotropy), clamp(a, 0.001, 1.0));
}

// D * Vis for one light (Burley anisotropic GGX, height-correlated Smith, 1/(4 NdotL NdotV)
// folded in). DEVIATION: NdotV and NdotL clamped at zero; upstream's can go negative at a
// normal-mapped silhouette.
float getLightSpecularAnisoGGX(float3 N, float3 V, float3 H, float3 L, float3 T, float3 B,
                               float2 alpha) {
    float at = alpha.x;
    float ab = alpha.y;
    float a2 = at * ab;
    float3 v = float3(ab * dot(T, H), at * dot(B, H), a2 * dot(N, H));
    float w2 = a2 / dot(v, v);
    float D = a2 * w2 * w2 / PI;

    float NoV = max(dot(N, V), 0.0);
    float NoL = max(dot(N, L), 0.0);
    float lambdaV = NoL * length(float3(at * dot(T, V), ab * dot(B, V), NoV));
    float lambdaL = NoV * length(float3(at * dot(T, L), ab * dot(B, L), NoL));
    return D * 0.5 / max(lambdaV + lambdaL, 1e-5);
}

// IBL reflection direction: the normal bent toward the plane of B and V, more with intensity
// and roughness. DEVIATION: unbent when B is parallel to V (upstream normalizes zero).
float3 getReflDirAniso(float3 N, float3 V, float3 B, float gloss, float anisotropy) {
    float roughness = sqrt(1.0 - min(gloss, 1.0));
    float3 anisoNormal = cross(cross(B, V), B);
    float bend = 1.0 - anisotropy * (1.0 - roughness);
    float bend4 = bend * bend * bend * bend;
    float3 bentNormal = dot(anisoNormal, anisoNormal) > 1e-12
        ? normalize(lerp(normalize(anisoNormal), normalize(N), bend4))
        : N;
    return reflect(-V, bentNormal);
}

// A light's diffuse term at n: Lambert or fast Oren-Nayar (the light loops inline the same for
// the shading normal); diffuse transmission evaluates it at the flipped normal.
float lightDiffuseTerm(float3 n, float3 v, float3 l, float roughness, bool orenNayar) {
    float nl = max(dot(n, l), 0.0);
    if (!orenNayar) {
        return nl;
    }
    float nv = max(dot(n, v), 0.0);
    float sigma2 = roughness * roughness;
    float onA = 1.0 - 0.5 * sigma2 / (sigma2 + 0.33);
    float onB = 0.45 * sigma2 / (sigma2 + 0.09);
    float sTerm = dot(l, v) - nl * nv;
    float tTerm = sTerm <= 0.0 ? 1.0 : max(max(nl, nv), 1e-4);
    return nl * (onA + onB * sTerm / tTerm);
}

// The receiver offset normal, on the side facing the light, so a back-lit surface does not
// offset into its own shadow.
float3 shadowNormalToward(float3 n, float3 l) {
    return (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_BIT) && dot(n, l) < 0.0) ? -n : n;
}

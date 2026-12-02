// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//

// Material flag bits (subset of the engine MaterialUniforms flags).
static const uint FLAG_HAS_BASECOLOR = 1u << 0;
static const uint FLAG_ALPHA_TEST   = 1u << 1;
static const uint FLAG_HAS_NORMAL   = 1u << 2;
static const uint FLAG_DOUBLE_SIDED = 1u << 3;
static const uint FLAG_BASE_UV1     = 1u << 4;   // per-map UV-set selection (uv1 when set)
static const uint FLAG_NORMAL_UV1   = 1u << 5;
static const uint FLAG_HAS_METALROUGH = 1u << 6;
static const uint FLAG_METALROUGH_UV1 = 1u << 7;
static const uint FLAG_SKYBOX         = 1u << 8;
static const uint FLAG_HAS_OCCLUSION  = 1u << 9;
static const uint FLAG_OCCLUSION_UV1  = 1u << 10;
static const uint FLAG_HAS_EMISSIVE   = 1u << 11;
static const uint FLAG_EMISSIVE_UV1   = 1u << 12;
static const uint FLAG_OCCLUDE_DIRECT = 1u << 13;   // Material::setOccludeDirect
static const uint FLAG_HAS_HEIGHTMAP  = 1u << 17;

// Specular occlusion modes (scene/constants.h SPECOCC_*, Material::setOccludeSpecular).
static const uint SPECOCC_NONE = 0u;
static const uint SPECOCC_AO = 1u;
static const uint SPECOCC_GLOSSDEPENDENT = 2u;

float2 applyUvTransform(float2 uv, float4 row0, float4 row1) {
    float3 h = float3(uv, 1.0);
    return float2(dot(h, row0.xyz), dot(h, row1.xyz));
}

// Distance attenuation: inverse-square with a range window, or linear when coneParams.z != 0.
// Range 0 extinguishes the light.
float distanceAttenuation(float dist, float range, float linearFalloff) {
    range = max(range, 1e-4);
    float t = clamp(dist / range, 0.0, 1.0);
    if (linearFalloff > 0.5) {
        return clamp(1.0 - t, 0.0, 1.0);
    }
    // 16 / (d^2 + 1), NOT 1 / d^2.
    float sqrDist = dist * dist;
    float invSq = 16.0 / (sqrDist + 1.0);
    float window = clamp(1.0 - t * t * t * t, 0.0, 1.0);
    return invSq * window * window;
}

// Spot cone falloff: a SMOOTHSTEP between the cone cosines (a ramp is dimmer across the penumbra).
float getSpotEffect(float innerConeCos, float outerConeCos, float cosAngle) {
    return smoothstep(outerConeCos, innerConeCos, cosAngle);
}


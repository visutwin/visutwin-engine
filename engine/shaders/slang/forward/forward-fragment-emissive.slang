// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
    // Emissive.
    float3 emissive = material.emissiveColor.rgb;
    if (vtFeatureEnabled(VT_FEATURE_EMISSIVE_MAP_BIT)) {
        // The map is decoded (sRGB) unless a float format; the factor is pre-linearised on the
        // CPU.
        const float3 emissiveSample = sampleEmissiveMap(uvEmissive).rgb;
        emissive *= vtFeatureEnabled(VT_FEATURE_EMISSIVE_MAP_LINEAR_BIT) ? emissiveSample : srgbToLinear(emissiveSample);
    }
    // `emissiveVertexColor` (bit 23): the vertex color tints emissive.
    if ((material.flags & (1u << 23)) != 0u) {
        emissive *= clamp(fragColor.rgb, 0.0, 1.0);
    }
    if (vtFeatureEnabled(VT_FEATURE_PROBE_LIGHTING_BIT)) {
        emissive = probeBake.emission;
    }
    // The tail adds it after the sheen and clearcoat, so neither attenuates it.

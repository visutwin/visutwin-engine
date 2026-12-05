// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// ── EVSM_16F sampling ──
// One-tailed Chebyshev with reduceLightBleeding(0.1) over warped moments; cleared pixels
// (moments.z == 0) synthesize lit moments.

import vtshadowevsm;

float chebyshevUpperBound(float2 moments, float mean, float minVariance) {
    float variance = max(moments.y - moments.x * moments.x, minVariance);
    float d = mean - moments.x;
    float pMax = variance / (variance + d * d);
    pMax = clamp((pMax - 0.1) / 0.9, 0.0, 1.0);   // reduceLightBleeding(0.1)
    return (mean <= moments.x) ? 1.0 : pMax;
}

float sampleShadowVSM16(int slot, float2 uv, float receiverZ, float vsmBias) {
    const float VSM_EXPONENT = kVsmExponent16F;
    float3 moments = directionalShadowTexel(slot, uv).xyz;
    float warped = exp(VSM_EXPONENT * (2.0 * receiverZ - 1.0));
    float2 stored = moments.xy + float2(warped, warped * warped) * (1.0 - moments.z);
    float depthScale = vsmBias * VSM_EXPONENT * warped;
    return chebyshevUpperBound(stored, warped, depthScale * depthScale);
}

// One cascade's visibility tap (VSM, PCSS or PCF), shared so the cross-cascade blend samples
// the neighbour through the same filter.
float sampleCascadeVisibility(int slot, float3 coord, int cascade) {
    float4 params = directionalShadowParams(slot);
    if (vtFeatureEnabled(VT_FEATURE_VSM_SHADOWS_BIT) && params.x > 1.5) {
        return sampleShadowVSM16(slot, coord.xy, coord.z, max(params.z, 1e-4));
    }
    if (vtFeatureEnabled(VT_FEATURE_PCSS_SHADOWS_BIT)) {
        return getShadowPCSSDirectional(slot, coord.xy,
            coord.z - params.z,
            directionalShadowPcssRadii(slot)[cascade],
            directionalShadowPcssDepthRanges(slot)[cascade]);
    }
    if (vtFeatureEnabled(VT_FEATURE_PCF1_SHADOWS_BIT)) {
        return pcf1Directional(slot, coord.xy, coord.z - params.z);
    }
    if (vtFeatureEnabled(VT_FEATURE_PCF5_SHADOWS_BIT)) {
        return pcf5x5Directional(slot, coord.xy, coord.z - params.z);
    }
    return pcf3x3Directional(slot, coord.xy, coord.z - params.z);
}

// From blendFactor x a cascade's end distance to its end, dither a growing share of fragments
// into the NEXT cascade so the resolution seam dissolves.
int ditherShadowCascadeIndex(float4 distances, int cascadeIndex, int cascadeCount, float blendFactor, float depth) {
    if (cascadeIndex < cascadeCount - 1) {
        float currentRangeEnd = distances[cascadeIndex];
        float transitionStart = blendFactor * currentRangeEnd;
        if (depth > transitionStart) {
            float transitionFactor = smoothstep(transitionStart, currentRangeEnd, depth);
            float dither = frac(sin(dot(vtFragCoord.xy, float2(12.9898, 78.233))) * 43758.5453);
            if (dither < transitionFactor) {
                cascadeIndex += 1;
            }
        }
    }
    return cascadeIndex;
}

// Directional shadow visibility (1 lit), `slot` from coneParams.w; 1 beyond the shadow distance.
float sampleDirectionalShadow(int slot, float3 worldPos, float viewDepth, float3 N, float3 L) {
    float4 params = directionalShadowParams(slot);
    if (params.x < 0.5) {
        return 1.0;
    }
    int cascadeCount = max(int(params.y), 1);
    float4 distances = directionalShadowDistances(slot);
    float2 params2 = directionalShadowParams2(slot);

    // Beyond the shadow distance the fragment is lit, and nothing is sampled.
    float shadowDistance = distances[cascadeCount - 1];
    if (viewDepth > shadowDistance) {
        return 1.0;
    }

    // Cascade = number of split distances the fragment is beyond.
    int cascade = 0;
    for (int i = 0; i < cascadeCount - 1; ++i) {
        if (viewDepth > distances[i]) {
            cascade = i + 1;
        }
    }
    // cascadeBlend is a FRACTION; 0 turns off both the dither and the fade.
    float cascadeBlend = params2.y;
    if (cascadeBlend > 0.0) {
        cascade = ditherShadowCascadeIndex(distances, cascade, cascadeCount, cascadeBlend, viewDepth);
    }

    // The whole normal bias in world units, whatever the angle; scaled by the sine, PCSS shadowed
    // bumpy receivers with themselves.
    float3 biased = worldPos + N * params2.x;

    // The cascade matrix yields atlas UV and [0, 1] depth after the divide.
    float4 sc = mul(float4(biased, 1.0), directionalShadowMatrix(slot, cascade));
    if (sc.w <= 0.0) {
        return 1.0;
    }
    float3 coord = sc.xyz / sc.w;
    // The receiver depth is SATURATED, not range-tested: the fit's far plane follows the
    // casters, and rejecting z > 1 cuts shadows off along a moving line. The UV test stays.
    // PCSS clamps where it samples, needing the true depth for its blocker distance.
    if (!vtFeatureEnabled(VT_FEATURE_PCSS_SHADOWS_BIT)) {
        coord.z = clamp(coord.z, 0.0, 1.0);
    }
    // No V flip: the matrix bakes the top-left atlas convention, which Vulkan's negative-height
    // viewport reproduces.
    if (coord.x < 0.0 || coord.x > 1.0 || coord.y < 0.0 || coord.y > 1.0) {
        return 1.0;
    }

    // PCF or EVSM, or PCSS when specialised (a light has exactly one shadow type).
    float visible = sampleCascadeVisibility(slot, coord, cascade);
    float shadowFactor = lerp(1.0, visible, params.w);

    // Fade to lit at the shadow distance, starting at cascadeBlend x the distance (upstream's
    // shader; its doc comment says otherwise).
    if (cascadeBlend > 0.0) {
        shadowFactor = lerp(shadowFactor, 1.0,
            smoothstep(cascadeBlend * shadowDistance, shadowDistance, viewDepth));
    }
    return shadowFactor;
}

// EVSM visibility of a VSM spot: the receiver is distance over range.
float sampleSpotShadowVSM16(int slot, float2 uv, float receiverZ, float vsmBias) {
    const float VSM_EXPONENT = kVsmExponent16F;
    float3 m = localShadowMoments(slot, uv).xyz;
    float warped = exp(VSM_EXPONENT * (2.0 * receiverZ - 1.0));
    float2 stored = m.xy + float2(warped, warped * warped) * (1.0 - m.z);
    float depthScale = vsmBias * VSM_EXPONENT * warped;
    return chebyshevUpperBound(stored, warped, depthScale * depthScale);
}

// Spot shadow visibility (1 lit); `lightDistance` is compared by a VSM slot.
float sampleSpotShadow(int slot, float3 worldPos, float3 N, float3 L, float lightDistance) {
    float4x4 m  = (slot == 0) ? lighting.localShadowMatrix0 : lighting.localShadowMatrix1;
    float4 sp = (slot == 0) ? lighting.localShadowParams0 : lighting.localShadowParams1;
    float4 pc = (slot == 0) ? lighting.localShadowPcss0 : lighting.localShadowPcss1;
    // A VSM spot (pcss.w): no normal offset.
    bool vsm = pc.w > 0.5;

    // The whole normal bias in world units, as the directional path.
    float3 biased = vsm ? worldPos : worldPos + N * sp.y;

    float4 sc = mul(float4(biased, 1.0), m);
    if (sc.w <= 0.0) {
        return 1.0;
    }
    float3 coord = sc.xyz / sc.w;
    // No V flip, as the cascade path.
    if (coord.x < 0.0 || coord.x > 1.0 || coord.y < 0.0 || coord.y > 1.0 ||
        coord.z < 0.0 || coord.z > 1.0) {
        return 1.0;
    }

    float receiver = coord.z - sp.x;
    // PCSS is a runtime branch: a non-zero search area marks a PCSS slot.
    float visible;
    if (vsm) {
        float receiverRatio = lightDistance / pc.z - sp.x;
        visible = (slot == 0)
            ? sampleSpotShadowVSM16(0, coord.xy, receiverRatio, sp.y)
            : sampleSpotShadowVSM16(1, coord.xy, receiverRatio, sp.y);
    } else if (pc.x > 0.0) {
        visible = (slot == 0)
            ? getShadowPCSSSpot(localShadowMap0, coord.xy, receiver, pc.x, pc.y, pc.z)
            : getShadowPCSSSpot(localShadowMap1, coord.xy, receiver, pc.x, pc.y, pc.z);
    } else {
        visible = (slot == 0)
            ? pcf3x3(localShadowMap0, coord.xy, receiver)
            : pcf3x3(localShadowMap1, coord.xy, receiver);
    }
    // Local shadows blend toward (1 - intensity) when occluded.
    return lerp(1.0 - clamp(sp.z, 0.0, 1.0), 1.0, visible);
}

// Omni cube shadow visibility: the stored depth is the perspective depth along the dominant
// axis, reconstructed here from the linear distance.
float sampleOmniShadow(int slot, float3 worldPos, float3 lightPos) {
    float4 op = (slot == 0) ? lighting.omniShadowParams0 : lighting.omniShadowParams1;
    float nearV = op.x, farV = op.y, bias = op.z, intensity = op.w;

    float3 dir = worldPos - lightPos;

    // PCSS is a runtime branch: a non-zero search area marks a PCSS slot.
    float4 pc = (slot == 0) ? lighting.localShadowPcss0 : lighting.localShadowPcss1;
    float visible;
    if (pc.x > 0.0) {
        visible = (slot == 0)
            ? getShadowPCSSOmni(omniShadowCube0, dir, pc.x, pc.y, pc.z, bias)
            : getShadowPCSSOmni(omniShadowCube1, dir, pc.x, pc.y, pc.z, bias);
    } else {
        float d = max(abs(dir.x), max(abs(dir.y), abs(dir.z)));
        // Relative bias before the projection: perspective depth is crushed against 1, so a
        // post-projection offset swallows real shadows.
        float dBiased = d * (1.0 - bias);
        float denom = (farV - nearV) * dBiased;
        float compareValue = farV * (dBiased - nearV) / max(denom, 1e-6);

        // Four diagonal taps: a single point fetch stair-steps.
        float3 t0 = normalize(dir);
        float3 up = abs(t0.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        float3 tx = normalize(cross(up, t0));
        float3 ty = cross(t0, tx);
        const float kOmniTapRadius = 0.0035;   // radians of cone half-angle
        visible = 0.0;
        for (int i = 0; i < 4; ++i) {
            float2 o = (i == 0) ? float2(-1.0, -1.0)
                   : (i == 1) ? float2( 1.0, -1.0)
                   : (i == 2) ? float2(-1.0,  1.0) : float2(1.0, 1.0);
            float3 tapDir = normalize(t0 + (tx * o.x + ty * o.y) * kOmniTapRadius);
            float tapOccluder = (slot == 0) ? shadowDepthRead(omniShadowCube0, tapDir)
                                            : shadowDepthRead(omniShadowCube1, tapDir);
            visible += (compareValue <= tapOccluder) ? 0.25 : 0.0;
        }
    }
    return lerp(1.0 - clamp(intensity, 0.0, 1.0), 1.0, visible);
}


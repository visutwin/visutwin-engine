// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// The shadow pass's fragment stages; the vertex stage is the forward family.
//
// The opacity frontend runs before depth is written, or a masked material casts its quad's
// shadow. The alpha is the SAME product the forward pass tests. The alpha test and dither are
// gated on their features (specialised away otherwise) and on the material flags (bit 0 base
// map, bit 19 opacity map, bits 29-31 shadow dither).

import vtshadowevsm;

// Discards the fragment when the caster's material says the surface is not there.
void applyShadowOpacity(ForwardVertexOut input)
{
    // What the clipping planes clip casts no shadow and writes no prepass depth.
    applyClipPlanes(input.worldPos);
    // A crossfading level casts the complementary half of the texels.
    applyLodFade(input.position.xy, input.lodFade);
    // Without the alpha test or dither the specialised function has no discard, keeping early
    // depth testing on Apple GPUs.
    const bool alphaTest = vtFeatureEnabled(VT_FEATURE_ALPHA_TEST_BIT);
    const bool shadowDither = vtFeatureEnabled(VT_FEATURE_SHADOW_DITHER_BIT);
    if (!alphaTest && !shadowDither) {
        return;
    }
    float alpha = material.baseColor.a;
    const bool uv1 = (material.flags & FLAG_BASE_UV1) != 0u;
    if ((material.flags & FLAG_HAS_BASECOLOR) != 0u) {
        const float2 uvBase = applyUvTransform(uv1 ? input.uv1 : input.uv0, material.baseColorTransform0,
            material.baseColorTransform1);
        alpha *= sampleBaseColorMap(uvBase).a;
    }
    if ((material.flags & (1u << 19)) != 0u) {
        const float2 uvOpacity = applyUvTransform(uv1 ? input.uv1 : input.uv0, material.opacityTransform0,
            material.opacityTransform1);
        alpha *= sampleOpacityMap(uvOpacity)[int(material.opacityTransform0.w)];
    }
    if (alphaTest && (material.flags & FLAG_ALPHA_TEST) != 0u && alpha < material.alphaCutoff) {
        discard;
    }
    // A partially opaque caster discards the forward dither's pattern: a thinned shadow.
    const uint shadowDitherMode = (material.flags >> 29) & 0x7u;
    if (shadowDither && shadowDitherMode != 0u) {
        const float ditherStrength = material.dispersionParams.y;
        const float ditherAlpha = ditherStrength >= 0.0 ? ditherStrength : alpha;
        if (ditherDiscards(shadowDitherMode, input.position.xy, ditherAlpha, input.ditherId)) {
            discard;
        }
    }
}

// A VSM spot's pass stores distance / range: the light and far plane are recovered from the
// pass's view-projection. False for an orthographic pass.
bool shadowDistanceRatio(float4x4 vp, float3 worldPos, out float ratio)
{
    const float4 r0 = float4(vp[0][0], vp[1][0], vp[2][0], vp[3][0]);
    const float4 r1 = float4(vp[0][1], vp[1][1], vp[2][1], vp[3][1]);
    const float4 r2 = float4(vp[0][2], vp[1][2], vp[2][2], vp[3][2]);
    const float4 r3 = float4(vp[0][3], vp[1][3], vp[2][3], vp[3][3]);
    ratio = 0.0;
    if (dot(r3.xyz, r3.xyz) < 1e-12) {
        return false;
    }
    const float3 c01 = cross(r0.xyz, r1.xyz);
    const float3 c13 = cross(r1.xyz, r3.xyz);
    const float3 c30 = cross(r3.xyz, r0.xyz);
    const float det = dot(r0.xyz, c13);
    const float3 lightPos = -(r0.w * c13 + r1.w * c30 + r3.w * c01) / det;
    const float3 forwardDir = normalize(r3.xyz);
    const float a = -dot(r2.xyz, forwardDir);
    const float b = dot(r2.xyz, lightPos) + r2.w;
    const float farClip = b / (a + 1.0);
    ratio = min(distance(worldPos, lightPos) / farClip, 0.99999);
    return true;
}

[shader("fragment")]
void shadowOpacityFragment(ForwardVertexOut input)
{
    applyShadowOpacity(input);
}

// EVSM_16F moments: (exp(c z'), exp(c z')^2, 1, 1), z' = 2 depth - 1; z = 1 marks "rendered",
// cleared texels (all 0) read as lit.
[shader("fragment")]
float4 shadowVsmFragment(ForwardVertexOut input) : SV_Target0
{
    applyShadowOpacity(input);
    float depth = input.position.z;
    float distanceRatio;
    if (shadowDistanceRatio(drawViewProjection(), input.worldPos, distanceRatio)) {
        depth = distanceRatio;
    }
    // A degenerate triangle can rasterise depth outside [0, 1] or NaN, which the warp blows up;
    // the NaN test is on the bits (fast math may drop a comparison).
    const uint bits = asuint(depth);
    const bool isNan = (bits & 0x7F800000u) == 0x7F800000u && (bits & 0x007FFFFFu) != 0u;
    if (isNan || depth < 0.0 || depth > 1.0) {
        discard;
    }
    const float VSM_EXPONENT = kVsmExponent16F;
    const float warped = exp(VSM_EXPONENT * (2.0 * depth - 1.0));
    return float4(warped, warped * warped, 1.0, 1.0);
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
// Screen-space contact shadows (RenderPassContactShadows): for each pixel of the scene depth,
// a short march from the visible surface toward a directional light, in world space, each
// step projected back to the screen. A step that falls behind the depth there, by less than
// the thickness an occluder is taken to have, is in that occluder's shadow. Up to two lights,
// one per channel: r and g hold how much of each reaches the surface (1 where the light is
// not marched), which the forward light loop multiplies the light by.
//
// The steps start a different fraction of a step along the ray at each pixel (interleaved
// gradient noise, moved every frame while the camera is jittered so that a temporal resolve
// averages it), which trades the bands of a fixed step for noise.
import vtquad;
#include "bindings.slang"

struct ContactShadowUniforms
{
    float4x4 viewProjection;          // the one the depth was drawn with, jitter included
    float4x4 viewProjectionInverse;
    float4 toLight0;        // xyz the unit direction toward the light, w 1 when marched
    float4 toLight1;
    float4 params;          // length (world units), thickness (world units), steps, intensity
    float4 cameraParams;    // near, far, 1 if orthographic, the noise offset of the frame
    float4 size;            // width, height, 1 / width, 1 / height of the depth
};
VT_DECLARE_QUAD_UNIFORMS(ContactShadowUniforms, u)
VT_DECLARE_QUAD_DEPTH_INPUT0(depthTexture)

float linearDepth(float raw)
{
    return quadLinearDepth(raw, u.cameraParams.x, u.cameraParams.y, u.cameraParams.z > 0.5);
}

float interleavedGradientNoise(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// How much of the light reaches `world`: 1, or less where a step of the march is occluded.
float marchToward(float3 world, float3 toLight, float noise)
{
    const int steps = int(u.params.z);
    for (int i = 0; i < steps; ++i) {
        const float t = (float(i) + noise) / float(steps);
        const float4 clip = mul(float4(world + toLight * (t * u.params.x), 1.0), u.viewProjection);
        if (clip.w <= 1e-6) {
            break;
        }
        const float3 ndc = clip.xyz / clip.w;
        const float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || ndc.z > 1.0) {
            break;
        }
        const float rayDepth = linearDepth(ndc.z * 0.5 + 0.5);
        const float sceneDepth = linearDepth(depthTexture.SampleLevel(uv, 0.0));
        // Behind what the depth shows there, by more than the depth's own error at that
        // distance and less than the occluder's thickness.
        const float behind = rayDepth - sceneDepth;
        if (behind > 0.002 * rayDepth + 0.02 * u.params.y && behind < u.params.y) {
            // An occluder found near the end of the march fades in, so the shadow has no
            // hard end where the march stops.
            return 1.0 - u.params.w * (1.0 - smoothstep(0.75, 1.0, t));
        }
    }
    return 1.0;
}

[shader("vertex")]
QuadVarying contactShadowsVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

[shader("fragment")]
float4 contactShadowsFragment(QuadVarying input) : SV_Target0
{
    const float raw = depthTexture.SampleLevel(input.uv, 0.0);
    if (raw >= 1.0) {
        return float4(1.0, 1.0, 0.0, 1.0);   // the sky
    }
    const float4 clip = float4(input.uv.x * 2.0 - 1.0, 1.0 - 2.0 * input.uv.y, raw * 2.0 - 1.0, 1.0);
    const float4 position = mul(clip, u.viewProjectionInverse);
    const float3 world = position.xyz / position.w;
    const float noise = interleavedGradientNoise(floor(input.uv * u.size.xy) + u.cameraParams.w);

    float2 visibility = float2(1.0, 1.0);
    if (u.toLight0.w > 0.5) {
        visibility.x = marchToward(world, u.toLight0.xyz, noise);
    }
    if (u.toLight1.w > 0.5) {
        visibility.y = marchToward(world, u.toLight1.xyz, noise);
    }
    return float4(visibility, 0.0, 1.0);
}

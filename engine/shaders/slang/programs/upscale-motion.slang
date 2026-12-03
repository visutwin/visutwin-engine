// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
// Every pixel's motion for a platform temporal scaler (RenderPassTemporalUpscale): the previous
// position of its surface minus this one, in UV with v down and no jitter. A pixel the motion-vector
// map marks (alpha 1) takes the map's, every other the camera's, from the depth.
import vtquad;
#include "bindings.slang"

struct UpscaleMotionUniforms
{
    float4x4 previousClipFromClip;   // this frame's clip space to the previous frame's, both jitters out
    float4 params;                   // x = 1 with a motion-vector map
};
VT_DECLARE_QUAD_UNIFORMS(UpscaleMotionUniforms, u)

VT_DECLARE_QUAD_DEPTH_INPUT0(depthTexture)
VT_DECLARE_QUAD_POINT_INPUT1(motionTexture)

[shader("vertex")]
QuadVarying upscaleMotionVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

[shader("fragment")]
float4 upscaleMotionFragment(QuadVarying input) : SV_Target0
{
    const float2 uv = input.uv;
    if (u.params.x > 0.5) {
        const float4 mover = motionTexture.SampleLevel(uv, 0.0);
        if (mover.a > 0.5) {
            // The map holds uv - previous uv.
            return float4(-mover.xy, 0.0, 1.0);
        }
    }
    const float depth = depthTexture.SampleLevel(uv, 0.0);
    const float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - 2.0 * uv.y, depth * 2.0 - 1.0, 1.0);
    const float4 previous = mul(clip, u.previousClipFromClip);
    float2 motion = float2(0.0, 0.0);
    if (previous.w > 1e-6) {
        motion = (previous.xy / previous.w - clip.xy) * float2(0.5, -0.5);
    }
    return float4(motion, 0.0, 1.0);
}

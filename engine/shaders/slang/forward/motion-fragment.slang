// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
// The motion-vector pass's fragment stage. The vertex stage is the forward family under
// VT_MOTION_PROGRAM, which hands on where the surface is on screen now and where it was a
// frame ago (forwardMotion).
//
// The value written is uv - historyUv in UV units (v down): what a temporal pass subtracts
// from a pixel's uv to find the same surface in its history. The current frame's jitter and
// the previous frame's are already taken out on the CPU, in the matrix the previous position
// is projected with, so the value is that of the unjittered images. Alpha 1 marks the texel as
// written; a texel the pass cleared (alpha 0) belongs to a surface that did not move, whose
// history is found through the scene depth.

// How far a value may point, in screen widths: beyond the frame there is no history to find,
// and an unbounded value would only cost the half floats their precision near zero.
static const float kMotionLimit = 4.0;

[shader("fragment")]
float4 motionFragment(ForwardVertexOut input) : SV_Target0
{
    // What the material cuts away moved nothing: the surface behind it keeps its own answer.
    applyShadowOpacity(input);
    const float2 current = input.motionCurrent.xy / input.motionCurrent.z;
    // Behind the previous camera: no position on its screen.
    if (input.motionPrevious.z <= 1.0e-6) {
        return float4(kMotionLimit, kMotionLimit, 0.0, 1.0);
    }
    const float2 previous = input.motionPrevious.xy / input.motionPrevious.z;
    const float2 motion = clamp(current - previous, float2(-kMotionLimit, -kMotionLimit),
        float2(kMotionLimit, kMotionLimit));
    return float4(motion, 0.0, 1.0);
}

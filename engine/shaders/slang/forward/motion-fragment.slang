// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
// The motion-vector pass's fragment stage over the forward vertex family (VT_MOTION_PROGRAM).
// Writes uv - historyUv (v down) of the unjittered images (both jitters are taken out in the
// previous matrix); alpha 1 marks a written texel, 0 one whose history the depth finds.

// The largest value, in screen widths: beyond the frame there is no history.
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

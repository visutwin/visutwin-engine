// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// GPU instance culling, one thread per instance: each bounding sphere against six planes, the
// visible ones appended (atomic instance count) for the indirect draw. `occlusion` also tests
// against the Hi-Z pyramid (`vtscenemaps`): the sphere's box projected by occlusionMatrix, at the
// level where it spans at most 2x2 texels, dropped only when its nearest depth is beyond every
// covered texel's farthest. Anything uncertain is kept.
//
// @variant frustum: CULL_FRUSTUM=1
// @variant occlusion: CULL_OCCLUSION=1
import vtdispatch;
import vtinstancecull;
import vtinstancerecord;
#if defined(CULL_OCCLUSION)
import vthizocclusion;
#endif

[shader("compute")]
[numthreads(64, 1, 1)]
void instanceCull(uint3 tid : SV_DispatchThreadID)
{
    // A thread per instance, spread over rows of workgroups past the per-dimension limit.
    const uint4 dispatch = uint4(params.instanceCount, 1, 1, params.dispatchRowThreads);
    if (!dispatchThreadInRange(tid, dispatch)) {
        return;
    }
    const uint index = dispatchThreadIndex(tid, dispatch);
    const float3 center = input[index].columns[3].xyz;
    for (int p = 0; p < 6; ++p) {
        const float4 plane = params.frustumPlanes[p];
        if (dot(plane.xyz, center) + plane.w < -params.boundingSphereRadius) {
            return;
        }
    }
#if defined(CULL_OCCLUSION)
    if (params.occlusion.x != 0.0 && hiZOccluded(center, params.occlusion.y, params.occlusionMatrix)) {
        return;
    }
#endif
    uint slot;
    InterlockedAdd(args[1], 1u, slot);
    // The record, tagged with where it came from (see InstanceData).
    InstanceData record = input[index];
    record.columns[0].w = float(index + 1u);
    output[slot] = record;
}

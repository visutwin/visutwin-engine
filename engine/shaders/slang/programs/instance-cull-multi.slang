// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// The multi-mesh cull, a thread per instance: its member's sphere against six planes (and the
// Hi-Z pyramid under `occlusion`), a visible one appended to its member's range of the output and
// counted in its member's command.
//
// `occlusion-first` and `late` are the two phases of a two-phase cull, as in instance-cull.
//
// @variant frustum: CULL_FRUSTUM=1
// @variant occlusion: CULL_OCCLUSION=1
// @variant occlusion-first: CULL_OCCLUSION=1 CULL_RECORD_REJECTED=1
// @variant late: CULL_LATE=1
import vtdispatch;
import vtinstancecullmulti;
import vtinstancerecord;
#if defined(CULL_OCCLUSION) || defined(CULL_LATE)
import vthizocclusion;
#endif

[shader("compute")]
[numthreads(64, 1, 1)]
void instanceCullMulti(uint3 tid : SV_DispatchThreadID)
{
    const uint4 dispatch = uint4(params.counts.x, 1, 1, params.counts.z);
    if (!dispatchThreadInRange(tid, dispatch)) {
        return;
    }
    const uint index = dispatchThreadIndex(tid, dispatch);
    const uint m = drawIds[index];
    if (m >= params.counts.y) {
        return;
    }
    const CullMember member = members[m];
    const float3 center = input[index].columns[3].xyz;
#if defined(CULL_LATE)
    if (rejected[index] == 0u || hiZOccluded(center, member.radius.x, params.occlusionMatrix)) {
        return;
    }
#else
#if defined(CULL_RECORD_REJECTED)
    rejected[index] = 0u;
#endif
    const float planeRadius = member.radius.x * params.occlusion.y;
    for (int p = 0; p < 6; ++p) {
        const float4 plane = params.frustumPlanes[p];
        if (dot(plane.xyz, center) + plane.w < -planeRadius) {
            return;
        }
    }
#if defined(CULL_OCCLUSION)
    if (params.occlusion.x != 0.0 && hiZOccluded(center, member.radius.x, params.occlusionMatrix)) {
#if defined(CULL_RECORD_REJECTED)
        rejected[index] = 1u;
#endif
        return;
    }
#endif
#endif
    uint slot;
    InterlockedAdd(args[m * 5u + 1u], 1u, slot);
    InstanceData record = input[index];
    record.columns[0].w = float(index + 1u);
    output[member.draw.w + slot] = record;
}

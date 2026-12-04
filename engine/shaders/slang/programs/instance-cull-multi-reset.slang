// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// The multi-mesh cull's first dispatch, a thread per member: its command, instance count zeroed.
import vtdispatch;
import vtinstancecullmulti;

[shader("compute")]
[numthreads(64, 1, 1)]
void instanceCullMultiReset(uint3 tid : SV_DispatchThreadID)
{
    const uint4 dispatch = uint4(params.counts.y, 1, 1, params.counts.z);
    if (!dispatchThreadInRange(tid, dispatch)) {
        return;
    }
    const uint m = dispatchThreadIndex(tid, dispatch);
    const uint4 draw = members[m].draw;
    args[m * 5u + 0u] = draw.x;
    args[m * 5u + 1u] = 0u;
    args[m * 5u + 2u] = draw.y;
    args[m * 5u + 3u] = draw.z;
    args[m * 5u + 4u] = draw.w;
}

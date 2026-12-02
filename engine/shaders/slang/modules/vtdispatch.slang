// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.10.2026
//
// The threads of a dispatch set up with Compute::setupDispatchThreads: rounded up to whole
// workgroups and, past the per-dimension limit, spread over rows. The kernel takes
// Compute::dispatchThreads() (count in xyz, row width in w) in its own block as ONE uint4 (a
// uint3 then a scalar packs differently per backend) and passes it in:
//
//     if (!dispatchThreadInRange(id, params.dispatch)) { return; }
//     const uint index = dispatchThreadIndex(id, params.dispatch);
module vtdispatch;

/// The linear index of the thread, x varying fastest.
public uint dispatchThreadIndex(uint3 globalId, uint4 dispatch)
{
    return (globalId.z * dispatch.y + globalId.y) * dispatch.w + globalId.x;
}

/// True when the thread is one the dispatch was set up for.
public bool dispatchThreadInRange(uint3 globalId, uint4 dispatch)
{
    // A spread one-dimensional dispatch is rounded up to whole rows.
    if (dispatch.w != dispatch.x) {
        return dispatchThreadIndex(globalId, dispatch) < dispatch.x;
    }
    return all(globalId < dispatch.xyz);
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
// The gaussian splat depth sort on the GPU (GSplatGpuSorter), for one camera: which splats
// can be in view, in what order they blend (farthest first), and how many there are, written
// where the splat draw reads them: the order buffer and the instance count of an indirect
// draw. A counting sort over `bins` depth bins, in six kernels run one after another:
//
//   clear     zeroes the bin counts and writes the draw's arguments with no instances;
//   keys      a splat's bin from its centre's distance along the sort direction, or none when
//             the centre is behind the camera or further outside the frustum than a splat's
//             footprint can reach back from; counts the bin (an atomic add);
//   blocks    the count of each block of 256 bins;
//   offsets   where each bin starts: the blocks before it, then the bins before it in its
//             block. The last bin's end is the number of splats drawn;
//   scatter   each kept splat takes the next place of its bin (an atomic add);
//   bins      the places of a bin are taken in whatever order the threads ran: each bin of up
//             to 128 splats is put in index order, so the same view gives the same order every
//             frame and splats that share a bin do not trade places.
//
// @variant clear: GSPLAT_SORT_PASS=0
// @variant keys: GSPLAT_SORT_PASS=1
// @variant blocks: GSPLAT_SORT_PASS=2
// @variant offsets: GSPLAT_SORT_PASS=3
// @variant scatter: GSPLAT_SORT_PASS=4
// @variant bins: GSPLAT_SORT_PASS=5
import vtdispatch;

struct GSplatSortParams
{
    float4x4 clipFromLocal;   // the splats' space to the camera's clip space
    float4 direction;         // xyz the sort direction in the splats' space, w the nearest distance along it
    float4 range;             // x bins per unit of distance, y the |NDC| beyond which a centre is culled
    uint4 dispatch;           // this kernel's threads (x, 1, 1) and row width (Compute::dispatchThreads)
    uint4 counts;             // splats, bins, blocks of 256 bins, the first word of the draw's arguments
    uint4 draw;               // the draw's index count, first index and base vertex
};

// Every kernel binds all of them: the parameters are bound in name order.
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> args : register(u0);        // the device's indirect draw arguments
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> cursor : register(u1);      // the next free place of each bin
[[vk::binding(2, 0)]] RWStructuredBuffer<uint> histogram : register(u2);   // splats per bin, then per block
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> keys : register(u3);        // each splat's bin, ~0 when culled
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> order : register(u4);       // splat indices, farthest first
[[vk::binding(5, 0)]] StructuredBuffer<uint> splats : register(t5);        // ten words a splat, the centre first
[[vk::binding(6, 0)]] RWStructuredBuffer<uint> starts : register(u6);      // the first place of each bin
[[vk::binding(7, 0)]] ConstantBuffer<GSplatSortParams> params : register(b7);

static const uint kCulled = 0xFFFFFFFFu;
static const uint kBlockBins = 256u;
static const uint kLongestTidyBin = 128u;

[shader("compute")]
[numthreads(64, 1, 1)]
void gsplatSort(uint3 tid : SV_DispatchThreadID)
{
    if (!dispatchThreadInRange(tid, params.dispatch)) {
        return;
    }
    const uint index = dispatchThreadIndex(tid, params.dispatch);
    const uint bins = params.counts.y;

#if GSPLAT_SORT_PASS == 0
    histogram[index] = 0u;
    if (index == 0u) {
        const uint first = params.counts.w;
        args[first] = params.draw.x;
        args[first + 1u] = 0u;
        args[first + 2u] = params.draw.y;
        args[first + 3u] = params.draw.z;
        args[first + 4u] = 0u;
    }
#elif GSPLAT_SORT_PASS == 1
    const uint base = index * 10u;
    const float3 center = float3(asfloat(splats[base]), asfloat(splats[base + 1u]), asfloat(splats[base + 2u]));
    const float4 clip = mul(float4(center, 1.0), params.clipFromLocal);
    uint key = kCulled;
    if (clip.w > 0.0 && all(abs(clip.xy) <= params.range.y * clip.w)) {
        const float along = (dot(center, params.direction.xyz) - params.direction.w) * params.range.x;
        const uint bin = uint(clamp(along, 0.0, float(bins - 1u)));
        key = bins - 1u - bin;   // farthest first
        uint before;
        InterlockedAdd(histogram[key], 1u, before);
        // No bin holds this many; reading the count keeps Apple's compiler from warning that
        // the add's result is unused.
        if (before == kCulled) {
            key = kCulled;
        }
    }
    keys[index] = key;
#elif GSPLAT_SORT_PASS == 2
    uint sum = 0u;
    for (uint i = 0u; i < kBlockBins; ++i) {
        sum += histogram[index * kBlockBins + i];
    }
    histogram[bins + index] = sum;
#elif GSPLAT_SORT_PASS == 3
    const uint block = index / kBlockBins;
    uint start = 0u;
    for (uint b = 0u; b < block; ++b) {
        start += histogram[bins + b];
    }
    for (uint i = block * kBlockBins; i < index; ++i) {
        start += histogram[i];
    }
    starts[index] = start;
    cursor[index] = start;
    if (index == bins - 1u) {
        args[params.counts.w + 1u] = start + histogram[index];
    }
#elif GSPLAT_SORT_PASS == 4
    const uint key = keys[index];
    if (key != kCulled) {
        uint place;
        InterlockedAdd(cursor[key], 1u, place);
        order[place] = index;
    }
#else
    const uint count = histogram[index];
    if (count < 2u || count > kLongestTidyBin) {
        return;
    }
    const uint first = starts[index];
    for (uint i = 1u; i < count; ++i) {
        const uint value = order[first + i];
        uint j = i;
        while (j > 0u && order[first + j - 1u] > value) {
            order[first + j] = order[first + j - 1u];
            --j;
        }
        order[first + j] = value;
    }
#endif
}

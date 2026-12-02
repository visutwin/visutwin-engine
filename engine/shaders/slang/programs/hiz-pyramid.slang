// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.11.2026
//
// One level of a Hi-Z pyramid (HiZPyramidGenerator): RG32F, the nearest (r) and farthest (g)
// depth of the texels covered above. Level 0 is half the depth map. A texel covers the 2x2 at
// twice its coordinate, plus the odd source's last row or column, so every level is exact
// (read by coordinate, never filtered). Variants: `depth` reduces a depth texture, `float` an
// R32F one, `reduce` a pyramid level, `copy` moves a level from the scratch texture back (a
// texture cannot be sampled while its level is the attachment). v = 0 is the top row.
//
// @variant depth: HIZ_DEPTH=1
// @variant float: HIZ_FLOAT=1
// @variant reduce: HIZ_REDUCE=1
// @variant copy: HIZ_COPY=1
import vtquad;
#include "bindings.slang"

struct HiZUniforms
{
    int4 source;   // xy: the source's size, z: the source level (reduce), w: unused
    int4 target;   // xy: the size of the level written
};
VT_DECLARE_QUAD_UNIFORMS(HiZUniforms, u)
#if defined(HIZ_DEPTH)
VT_DECLARE_QUAD_DEPTH_INPUT0(sourceDepth)
#else
VT_DECLARE_QUAD_TEXEL_INPUT0(sourceTexture)
#endif

[shader("vertex")]
QuadVarying hiZVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

// The nearest and farthest depth of one source texel.
float2 sourceTexel(int2 texel)
{
#if defined(HIZ_DEPTH)
    const float depth = sourceDepth.SampleLevel((float2(texel) + 0.5) / float2(u.source.xy), 0.0);
    return float2(depth, depth);
#elif defined(HIZ_FLOAT)
    const float depth = sourceTexture.Load(int3(texel, 0)).r;
    return float2(depth, depth);
#else
    return sourceTexture.Load(int3(texel, u.source.z)).rg;
#endif
}

[shader("fragment")]
float4 hiZFragment(QuadVarying input) : SV_Target0
{
    const int2 target = u.target.xy;
    const int2 texel = min(int2(input.uv * float2(target)), target - int2(1, 1));
#if defined(HIZ_COPY)
    return float4(sourceTexture.Load(int3(texel, 0)).rg, 0.0, 1.0);
#else
    const int2 size = u.source.xy;
    const int2 first = texel * 2;
    // The 2x2 block, plus the odd source's last column or row at the last texel.
    int2 last = min(first + int2(1, 1), size - int2(1, 1));
    if (texel.x == target.x - 1) {
        last.x = size.x - 1;
    }
    if (texel.y == target.y - 1) {
        last.y = size.y - 1;
    }
    float2 range = float2(1.0, 0.0);
    for (int y = first.y; y <= last.y; y++) {
        for (int x = first.x; x <= last.x; x++) {
            const float2 value = sourceTexel(int2(x, y));
            range = float2(min(range.x, value.x), max(range.y, value.y));
        }
    }
    return float4(range, 0.0, 1.0);
#endif
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.11.2026
//
// One mip level from the level above for the Gaussian mipmap filter (GaussianMipmapGenerator):
// 13 bilinear taps approximating a Gaussian over about 6x6 texels. `copy` carries a level from
// the scratch texture back into the chain (a texture cannot be sampled while its level is the
// attachment); the level fills only the scratch's corner, so the uv is scaled to it.
//
// @variant gaussian: MIPMAP_GAUSSIAN=1
// @variant copy: MIPMAP_COPY=1
import vtquad;
#include "bindings.slang"

struct MipmapUniforms
{
    float4 source;   // xy: the source level's texel size, z: the source level, w: unused
    float4 scale;    // xy: the copy's uv scale (the level's size over the scratch's)
};
VT_DECLARE_QUAD_UNIFORMS(MipmapUniforms, u)
VT_DECLARE_QUAD_INPUT0(sourceTexture)

[shader("vertex")]
QuadVarying mipmapVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

// A tap clamped to the level's edge texels: the taps reach two texels past the edge, and the
// texture's own sampler (Vulkan's quad inputs) may wrap.
float4 tap(float2 uv, float x, float y)
{
    const float2 texel = u.source.xy;
    const float2 at = clamp(uv + float2(x, y) * texel, 0.5 * texel, 1.0 - 0.5 * texel);
    return sourceTexture.SampleLevel(at, u.source.z);
}

[shader("fragment")]
float4 mipmapFragment(QuadVarying input) : SV_Target0
{
    const float2 uv = input.uv;
#if defined(MIPMAP_COPY)
    return tap(uv * u.scale.xy, 0.0, 0.0);
#else
    return tap(uv, 0.0, 0.0) * 0.125 +
        (tap(uv, -2.0, 2.0) + tap(uv, 2.0, 2.0) + tap(uv, -2.0, -2.0) + tap(uv, 2.0, -2.0)) * 0.03125 +
        (tap(uv, 0.0, 2.0) + tap(uv, -2.0, 0.0) + tap(uv, 2.0, 0.0) + tap(uv, 0.0, -2.0)) * 0.0625 +
        (tap(uv, -1.0, 1.0) + tap(uv, 1.0, 1.0) + tap(uv, -1.0, -1.0) + tap(uv, 1.0, -1.0)) * 0.125;
#endif
}

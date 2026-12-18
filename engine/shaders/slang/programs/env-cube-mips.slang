// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// One mip of one face of a gamma-encoded cube as the LINEAR average of its level-0 texels
// (a blit averages encoded values and darkens bright features). Taps land on texel centres.
// `linear` serves a cube storing linear colours: a plain average. `stage` splits the average in
// two, through a linear copy of a coarse level, so no fragment reads the whole face.
//
// @variant gamma: CUBE_MIPS_GAMMA=1
// @variant linear: CUBE_MIPS_LINEAR=1
import vtquad;
import vtenv;
import vtsrgb;
#include "bindings.slang"

struct MipUniforms
{
    uint face;         // 0..5
    uint level;        // the target level; each target texel covers 2^level source texels a side
    uint sourceSize;   // the source's level-0 face size
    uint stage;        // 0: source to target; 1: the linear average, not encoded; 2: from such an average
};
VT_DECLARE_QUAD_UNIFORMS(MipUniforms, u)
VT_DECLARE_QUAD_CUBE_INPUT0(sourceCube)

[shader("vertex")]
QuadVarying cubeMipsVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

[shader("fragment")]
float4 cubeMipsFragment(QuadVarying input) : SV_Target0
{
    const uint block = 1u << u.level;
    const uint targetSize = max(u.sourceSize >> u.level, 1u);
    const uint2 texel = min(uint2(clamp(input.uv, 0.0, 1.0) * float(targetSize)), uint2(targetSize - 1u));
    const float invSize = 1.0 / float(u.sourceSize);

    float3 sum = float3(0.0, 0.0, 0.0);
    float alpha = 0.0;
    for (uint y = 0u; y < block; ++y) {
        for (uint x = 0u; x < block; ++x) {
            const float2 uv = (float2(texel * block + uint2(x, y)) + 0.5) * invSize;
            const float4 s = sourceCube.SampleLevel(cubeFaceUvToDir(u.face, uv), 0.0);
#if defined(CUBE_MIPS_LINEAR)
            sum += s.rgb;
#else
            sum += u.stage == 2u ? s.rgb : srgbToLinear(s.rgb);
#endif
            alpha += s.a;
        }
    }
    const float count = float(block * block);
#if defined(CUBE_MIPS_LINEAR)
    return float4(sum / count, alpha / count);
#else
    return float4(u.stage == 1u ? sum / count : linearToSrgb(sum / count), alpha / count);
#endif
}

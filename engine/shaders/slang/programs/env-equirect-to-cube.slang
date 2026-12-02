// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// One cube face from an equirect (input 0), decoded and RGBP-packed on request. The face mapping
// is the hardware's, so sampling along d returns equirect(d); the bakes rely on it.
import vtquad;
import vtenv;
#include "bindings.slang"

struct FaceUniforms
{
    uint face;         // 0..5
    uint decodeSrgb;
    uint encodeRgbp;
    uint pad1;
};
VT_DECLARE_QUAD_UNIFORMS(FaceUniforms, u)
VT_DECLARE_QUAD_INPUT0(sourceEquirect)

[shader("vertex")]
QuadVarying equirectToCubeVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

[shader("fragment")]
float4 equirectToCubeFragment(QuadVarying input) : SV_Target0
{
    const float2 uv = clamp(input.uv, float2(0.0, 0.0), float2(1.0, 1.0));
    const float3 dir = cubeFaceUvToDir(u.face, uv);
    const float4 raw = sourceEquirect.Sample(dirToUvEquirect(dir));
    const float3 color = decodeIfSrgb(raw.rgb, u.decodeSrgb != 0u);
    return (u.encodeRgbp != 0u) ? packRgbp(color) : float4(color, 1.0);
}

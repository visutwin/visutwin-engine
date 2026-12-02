// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// What every fullscreen pass shares: the vertex input (position at 0, uv0 at 2), the varying
// and quadPassThrough; each program declares its own entry over it. Not named `quad`, which
// collides with Slang's own.
module vtquad;

public struct QuadVertexIn
{
    public float3 position : POSITION;
    public float3 normal : NORMAL;
    public float2 uv0 : TEXCOORD0;
};

public struct QuadVarying
{
    public float4 position : SV_Position;
    public float2 uv : TEXCOORD0;
};

public QuadVarying quadPassThrough(QuadVertexIn input)
{
    QuadVarying output;
    output.position = float4(input.position, 1.0);
    output.uv = input.uv0;
    return output;
}

/// A standard [0, 1] depth sample (near 0, far 1) as the positive linear view-space distance:
/// perspective or, with `orthographic`, the linear depth range.
public float quadLinearDepth(float rawDepth, float cameraNear, float cameraFar, bool orthographic)
{
    if (orthographic) {
        return cameraNear + rawDepth * (cameraFar - cameraNear);
    }
    return (cameraNear * cameraFar) / (cameraFar - rawDepth * (cameraFar - cameraNear));
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// The shadow atlas's per-rect depth clear: depth 1 under ALWAYS in the current viewport. No
// colour output: declaring one without an attachment makes MoltenVK drop the depth write.
import vtquad;

struct ClearDepthVarying
{
    float4 position : SV_Position;
};

[shader("vertex")]
ClearDepthVarying clearDepthVertex(QuadVertexIn input)
{
    ClearDepthVarying output;
    output.position = float4(input.position.xy, 1.0, 1.0);
    return output;
}

[shader("fragment")]
void clearDepthFragment(ClearDepthVarying input)
{
}

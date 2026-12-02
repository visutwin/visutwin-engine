// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// The compose effect hooks with no effect: every slot is the identity, no debug view. With
// effects RenderPassCompose serves a generated file in its place (buildComposeEffects).

float4 composeSlotScene(float4 color, float2 uv)
{
    return color;
}

float3 composeSlotHdr(float3 color, float2 uv)
{
    return color;
}

float3 composeSlotLdr(float3 color, float2 uv)
{
    return color;
}

float3 composeSlotOutput(float3 color, float2 uv)
{
    return color;
}

float3 composeEffectDebug(uint view, float2 uv, float3 color)
{
    return float3(0.0, 0.0, 0.0);
}

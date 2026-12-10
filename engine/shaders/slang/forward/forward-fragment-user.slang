// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 17.10.2026
//
// Hooks of the lit fragment stage, replaced by a chunk override of this file
// (Material::setShaderChunk("forward-fragment-user", source)); the identity here. An override
// defines all three, reading Scene::setUserShaderData's lighting.userData[0..3] and userMap, and
// the draw's transforms (vtdraw: drawModel(), drawNormalMatrix()), bound to both stages.

// The lit colour (linear, before fog and tone mapping) from the lighting, linear `albedo`,
// shading normal and world position: a shading model of its own.
float3 forwardUserLitColor(float3 color, float3 albedo, float3 worldNormal, float3 worldPos)
{
    return color;
}

// The fog factor (1 unfogged) after the fog curve, before the fog is mixed in.
float forwardUserFogFactor(float fogFactor, float3 worldPos)
{
    return fogFactor;
}

// The colour as written: linear HDR on a camera frame, otherwise tone mapped and encoded.
float3 forwardUserFragmentEnd(float3 color, float3 worldPos, float3 worldNormal)
{
    return color;
}

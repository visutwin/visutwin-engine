// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.10.2026
//
// The local-space vertex hook: every mesh entry (not the sky, points or batches) passes its
// vertex through here in the MESH's space, after displacement and morphing, before the skin,
// instance and model transforms; the shadow program shares it. An override deforms the mesh.
void forwardLocalVertex(inout float3 position, inout float3 normal, inout float4 tangent, float2 uv0, float2 uv1)
{
}

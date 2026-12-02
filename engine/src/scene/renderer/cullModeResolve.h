// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 17.09.2026
//
#pragma once

#include "platform/graphics/constants.h"

namespace visutwin::canvas
{
    class GraphNode;
    class Material;

    /// The material's cull mode, honouring a `material_cullMode` / `cullMode` parameter (a map
    /// lookup: cache it per material in a hot loop).
    CullMode resolveMaterialCullMode(const Material* material);

    /// Swaps front and back culling under a mirrored (negative-determinant) world transform.
    CullMode applyNodeScaleFlip(CullMode mode, GraphNode* node);

    /// The cull mode one draw of `material` on `node` needs. Every pass rasterising a mesh
    /// instance sets it, depth-only passes included, or inherits the previous draw's.
    CullMode resolveCullMode(const Material* material, GraphNode* node);
}

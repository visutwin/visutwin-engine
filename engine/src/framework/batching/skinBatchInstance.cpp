// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// SkinBatchInstance implementation.
//
#include "skinBatchInstance.h"

#include "core/math/matrix4.h"
#include "platform/graphics/graphicsDevice.h"

namespace visutwin::canvas
{
    SkinBatchInstance::SkinBatchInstance(std::vector<GraphNode*> nodes)
        : _nodes(std::move(nodes)), _paletteVersion(GraphicsDevice::nextPaletteVersion())
    {
        _palette.resize(_nodes.size() * 16, 0.0f);
    }

    void SkinBatchInstance::updateMatrices()
    {
        // DEVIATION: column-major float4x4 straight from Matrix4, not upstream's transposed rows.
        // Matrix4 is 64 contiguous column-major bytes on every SIMD backend, so one memcpy per bone.
        static_assert(sizeof(Matrix4) == 64, "Matrix4 must be 64 bytes for palette memcpy");

        _paletteVersion = GraphicsDevice::nextPaletteVersion();

        const int count = static_cast<int>(_nodes.size());
        for (int i = 0; i < count; ++i)
        {
            const Matrix4& wt = _nodes[i]->worldTransform();
            std::memcpy(&_palette[i * 16], &wt, 64);
        }
    }

} // namespace visutwin::canvas

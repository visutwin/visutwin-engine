// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <memory>
#include <string>
#include <vector>

#include <core/math/vector3.h>
#include <core/shape/boundingBox.h>

namespace visutwin::canvas
{
    class GraphicsDevice;
    class VertexBuffer;

    /** A blend shape: per-vertex position (and optional normal) deltas, blended by weight. */
    class MorphTarget
    {
    public:
        std::string name;

        /** xyz per vertex; size = vertexCount * 3. */
        std::vector<float> deltaPositions;

        /** xyz per vertex; empty when the target has no normal deltas. */
        std::vector<float> deltaNormals;
    };

    /**
     * Morph targets of a mesh, shared by its MorphInstances.
     *
     * DEVIATION: all deltas are packed into one static buffer (slot 9) that the vertex shader
     * sums by the per-draw MorphParams (slot 10), instead of upstream's per-frame texture pass.
     */
    class Morph
    {
    public:
        Morph(std::vector<MorphTarget> targets, int vertexCount, GraphicsDevice* device);

        int targetCount() const { return static_cast<int>(_targets.size()); }
        int vertexCount() const { return _vertexCount; }
        const std::vector<MorphTarget>& targets() const { return _targets; }

        /** Packed delta buffer: targetCount * vertexCount pairs of float4 (pos, normal). */
        const std::shared_ptr<VertexBuffer>& deltaBuffer() const { return _deltaBuffer; }

        /**
         * Union of every target's delta bounds and the origin; a mesh instance grows its rest
         * bounds by it. One target at a time, not every target stacked at full weight.
         */
        const BoundingBox& aabb() const { return _aabb; }

    private:
        std::vector<MorphTarget> _targets;
        int _vertexCount = 0;
        std::shared_ptr<VertexBuffer> _deltaBuffer;
        BoundingBox _aabb;
    };
}

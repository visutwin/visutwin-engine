// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2026
//
// Splitting a bucket of mesh instances into the lists that each become ONE batch.
//
// A batch is one draw with one vertex buffer, one material and one set of flags,
// so mesh instances that disagree about any of those cannot share it. Merging
// them anyway does not fail — it produces a draw that renders the wrong thing:
// a vertex buffer read through the wrong layout is garbage geometry, and a
// caster merged with a non-caster silently gains or loses its shadow.
//
// Kept free of MeshInstance and of the GPU so the rules are unit-testable
// (tests/batchSplitTests.cpp). BatchManager describes each mesh instance as a
// BatchCandidate and maps the returned indices back.
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/shape/boundingBox.h"
#include "platform/graphics/vertexFormat.h"

namespace visutwin::canvas
{
    /** What decides whether one mesh instance can share a draw with another. */
    struct BatchCandidate
    {
        /** VertexFormat::batchingHash: the attribute set the merged buffer must have. */
        uint32_t formatBatchingHash = 0;

        int primitiveType = 0;

        /** The batch carries one of each of these, not one per source. */
        bool castShadow = false;
        bool receiveShadow = false;

        /** World bounds at prepare time, for the maxAabbSize split. */
        BoundingBox aabb;

        /** One batch draws with one mask. */
        uint32_t mask = 0;

        /** One stencil state per batch; `hasStencil` false means off and the keys are 0. */
        bool hasStencil = false;
        uint32_t stencilFrontKey = 0;
        uint32_t stencilBackKey = 0;

        uint8_t drawBucket = 127;

        /** Orders a translucent bucket. */
        double drawOrder = 0.0;
    };

    inline constexpr int kPackedVertexStride = 56;

    inline constexpr size_t kMaxDynamicBatchInstances = 1024;

    /**
     * Splits `candidates` into lists of indices, each valid to merge into one batch (a greedy
     * sweep, so interleaved compatible instances still meet).
     *
     * `maxAabbSize` caps every dimension of a batch's bounds (0 or less: no limit), keeping it
     * cullable. `dynamic` caps a list at kMaxDynamicBatchInstances. `translucent` takes candidates
     * in drawOrder and never merges one past a skipped candidate it overlaps (unless they share a
     * draw order). Mirroring is not a split key: the merge re-winds a mirrored source.
     */
    std::vector<std::vector<size_t>> splitBatchLists(const std::vector<BatchCandidate>& candidates,
        float maxAabbSize, bool dynamic, bool translucent = false);

    /**
     * Appends one source's triangle indices offset by `vertexOffset` (`indices` null: not indexed).
     * `reverseWinding` swaps two corners of each triangle, for a mirrored source.
     */
    void appendTriangleIndices(std::vector<uint32_t>& merged, const uint8_t* indices, int indexSize,
        int indexCount, int vertexCount, uint32_t vertexOffset, bool reverseWinding);

    /**
     * False if ANY instance of the entity is skinned or morphed: merging bakes the transform, and
     * a morphed mesh has the plain layout, so nothing else would stop it batching and then
     * standing still.
     */
    bool entityIsBatchable(const std::vector<bool>& instanceDeforms);

    /**
     * True when `format` is exactly the 56-byte packed layout, offsets and types included: the
     * merge reinterprets the source buffer as that struct.
     */
    bool formatIsPackedVertexLayout(const VertexFormat& format);
}

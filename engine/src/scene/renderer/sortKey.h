// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.09.2026
//
// The key the forward pass orders opaque draws on; a free function so a test can hold its
// bit layout.
#pragma once

#include <cstdint>

namespace visutwin::canvas
{
    /**
     * Packs the ordering fields into one integer, most significant first:
     *
     *   63..56  draw bucket   — stored inverted: the key sorts ascending and material-mesh
     *                           order draws the HIGHER bucket first, as back to front does
     *   55      alpha test    — masked materials after plain opaque ones (early depth)
     *   54..32  material ID   — identity, so draws of one material skip binding
     *   31..0   mesh ID       — `Mesh::id()`, never the address (coplanar order would follow
     *                           the heap)
     *
     * Every field owns its bits: never XOR fields together. `materialId` wraps at 23 bits.
     *
     * DEVIATION: a 64-bit key with the mesh folded in, not a 32-bit key and a separate
     * mesh tiebreak, so the comparator is one integer compare.
     */
    inline uint64_t makeForwardSortKey(const uint8_t drawBucket, const bool alphaTest,
        const uint32_t materialId, const uint32_t meshId)
    {
        const uint64_t bucket = 0xFFu - drawBucket;
        const uint64_t masked = alphaTest ? 1u : 0u;
        const uint64_t material = materialId & 0x7FFFFFu;
        const uint64_t mesh = meshId;
        return (bucket << 56) | (masked << 55) | (material << 32) | mesh;
    }

    /** The draw bucket a forward sort key was packed with. */
    inline uint8_t forwardSortKeyBucket(const uint64_t sortKey)
    {
        return static_cast<uint8_t>(0xFFu - (sortKey >> 56));
    }

    /**
     * Whether (keyA, distanceA) draws before (keyB, distanceB). The draw bucket is the primary
     * key: back to front draws the HIGHER bucket first, front to back the lower. Then the
     * signed view depth, then the forward key on an exact tie.
     */
    inline bool distanceSortsBefore(const uint64_t keyA, const float distanceA,
        const uint64_t keyB, const float distanceB, const bool backToFront)
    {
        const uint8_t bucketA = forwardSortKeyBucket(keyA);
        const uint8_t bucketB = forwardSortKeyBucket(keyB);
        if (bucketA != bucketB) {
            return backToFront ? bucketA > bucketB : bucketA < bucketB;
        }
        if (distanceA != distanceB) {
            return backToFront ? distanceA > distanceB : distanceA < distanceB;
        }
        return keyA < keyB;
    }
}

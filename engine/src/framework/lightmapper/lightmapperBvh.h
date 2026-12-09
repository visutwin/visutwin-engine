// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.09.2026
//
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/math/vector3.h"

namespace visutwin::canvas
{
    struct BvhTriangle
    {
        Vector3 a, b, c;
    };

    /// Möller-Trumbore ray/triangle. Returns the hit distance in `t`; hits closer
    /// than 1e-4 are rejected as self-intersection.
    bool rayTriangle(const Vector3& origin, const Vector3& direction, const BvhTriangle& tri, float& t);

    /// The same test, also returning the barycentric weights of `b` (`u`) and `c` (`v`) at the hit,
    /// with hits closer than `minDist` rejected.
    bool rayTriangle(const Vector3& origin, const Vector3& direction, const BvhTriangle& tri, float& t,
        float& u, float& v, float minDist = 1e-4f);

    /// The nearest hit of a ray: the triangle's index in the list given to build(), and where on it.
    struct BvhHit
    {
        float t = 0.0f;
        float u = 0.0f;   // weight of the triangle's b
        float v = 0.0f;   // weight of its c
        uint32_t triangle = 0;
    };

    /**
     * Any-hit and closest-hit BVH for the CPU lightmapper: median-split, collapsed to FOUR children per node so one
     * SIMD slab test covers them all; leaves hold up to four triangles.
     *
     * Kept invariants: boxes are PADDED so rounding never rejects a ray that hits a triangle inside
     * (brute force is then an exact oracle), and `slabMask` matches `slabMaskScalar` bit for bit,
     * NaN included (0 * inf; std::min / max ignore NaN, NEON's propagate it).
     */
    class LightmapperBvh
    {
    public:
        void build(const std::vector<BvhTriangle>& triangles);

        /// True if any triangle is hit at a distance in [1e-4, maxDist).
        bool anyHit(const Vector3& origin, const Vector3& direction, float maxDist) const;

        /// The nearest triangle hit at a distance above `minDist` and below `maxDist`, or false. A
        /// ray starting just off a surface may pass 0: a wall meeting that surface in a corner is
        /// then still hit however close.
        bool closestHit(const Vector3& origin, const Vector3& direction, float maxDist, BvhHit& hit,
            float minDist = 1e-4f) const;

        [[nodiscard]] size_t nodeCount() const { return _nodes.size(); }

        /// Four boxes as six 4-float arrays: min x, y, z then max x, y, z. Returns
        /// bit k set when box k may be hit within [0, maxDist]. Public for its test.
        using Boxes = std::array<const float*, 6>;
        static unsigned slabMask(const Boxes& boxes, const float origin[3],
            const float inverseDirection[3], float maxDist);
        static unsigned slabMaskScalar(const Boxes& boxes, const float origin[3],
            const float inverseDirection[3], float maxDist);

        /// Which implementation `slabMask` compiled to: "sse2", "neon" or "scalar".
        static const char* slabBackend();

    private:
        struct Builder;

        struct Node
        {
            std::array<float, 4> bminX{}, bminY{}, bminZ{};
            std::array<float, 4> bmaxX{}, bmaxY{}, bmaxZ{};
            /// Internal child: node index. Leaf child: first triangle in `_triangles`.
            std::array<int32_t, 4> child{};
            /// Triangles in a leaf child; 0 for an internal child.
            std::array<uint8_t, 4> count{};
            /// Bit k set when child k exists.
            uint8_t valid = 0;
        };

        std::vector<Node> _nodes;
        std::vector<BvhTriangle> _triangles;  // in leaf order, so each leaf is contiguous
        std::vector<uint32_t> _triangleIds;   // parallel to _triangles: the index given to build()
        int _maxDepth = 0;
    };
}

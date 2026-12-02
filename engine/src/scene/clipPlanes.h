// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2026
//
// Up to eight world-space clipping planes: a fragment with dot(normal, p) + distance < 0 for
// ANY plane is discarded, or under intersection only one behind ALL of them. A mesh instance's
// set and its camera's are tested separately.
//
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/shape/plane.h"

namespace visutwin::canvas
{
    /// The sets of clipping planes a draw is clipped by, as a shader variant input.
    enum ClipPlaneSets : uint32_t
    {
        CLIP_PLANES_NONE = 0,
        CLIP_PLANES_MESH = 1,     // the mesh instance's own planes (every pass, shadows included)
        CLIP_PLANES_CAMERA = 2,   // the camera's planes (the camera's passes, not shadows)
        // Not planes: the dithered visibility-range crossfade, carried in the same copy of the
        // material block.
        CLIP_LOD_FADE = 4,
        // The same, decided per instance in the vertex stage.
        CLIP_LOD_FADE_INSTANCED = 8,
    };

    class ClipPlanes
    {
    public:
        /// Further planes are ignored.
        static constexpr size_t kMaxPlanes = 8;

        void setPlanes(std::span<const Plane> planes);
        const std::vector<Plane>& planes() const { return _planes; }
        bool empty() const { return _planes.empty(); }

        void setIntersection(bool value);
        bool intersection() const { return _intersection; }

        /// Changes with the planes or mode, unique process-wide; 0 for a set that never had planes.
        uint64_t version() const { return _version; }

        /// (normal, distance) per plane, unused ones zero.
        void packPlanes(float (&out)[kMaxPlanes][4]) const;

        bool operator==(const ClipPlanes& other) const;

    private:
        void changed();

        std::vector<Plane> _planes;
        bool _intersection = false;
        uint64_t _version = 0;
    };
}

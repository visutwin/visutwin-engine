// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// Generated levels of detail for a render component's mesh instances (generateMeshLods,
// lodVisibilityRanges), crossfaded over each band; shadows draw the level their camera sees.
//
// Distances come from each node's world scale (and instance matrices) at call time: rescale,
// then updateRenderLodDistances. Instances with a limiting visibility range, splats, particles,
// storage draws and screen-space instances are left alone. Levels are never batched.
//
#pragma once

#include <vector>

#include "scene/geometry/meshLod.h"

namespace visutwin::canvas
{
    class MeshInstance;
    class RenderComponent;

    struct RenderLodOptions
    {
        MeshLodOptions simplify;
        LodDistanceOptions distances;
    };

    /// What generateRenderLods did.
    struct RenderLods
    {
        /// The instances given levels, and the levels added (owned by the component).
        std::vector<MeshInstance*> sources;
        std::vector<MeshInstance*> levels;
        /// Each level's number (1 the first after its source) and its source's index in `sources`.
        std::vector<int> levelNumbers;
        std::vector<int> levelSources;
        /// Each source's chain errors ([0] = 0), for updateRenderLodDistances.
        std::vector<std::vector<float>> errors;
    };

    /**
     * `cache` shares chains between components drawing the same mesh. An instance whose mesh
     * yields no level is left as it was.
     */
    RenderLods generateRenderLods(RenderComponent& render, const RenderLodOptions& options = {},
        MeshLodCache* cache = nullptr);

    /**
     * Recomputes the switch distances at the current scale, view or pixel error, without
     * simplifying again. Instances no longer in `render` are left alone.
     */
    void updateRenderLodDistances(RenderComponent& render, const RenderLods& lods, const LodDistanceOptions& options);

    /// Removes the added levels and gives the sources an unlimited range.
    void removeRenderLods(RenderComponent& render, const RenderLods& lods);
}

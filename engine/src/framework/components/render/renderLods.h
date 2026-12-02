// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// Generated levels of detail for the mesh instances of a render component: each instance's
// mesh is simplified into a chain (generateMeshLods), every level after the first is added to
// the component as a mesh instance of its own (MeshInstance::cloneWithMesh: same node, material,
// settings, skin and morph state), and the levels are given visibility ranges that hand over
// from one to the next where the next one's error falls under the pixel error
// (lodVisibilityRanges), with a dithered crossfade over each band. Shadows follow: a shadow pass
// draws the level the camera it is fitted for sees.
//
// The distances are worked out from the world scale of each instance's node when this runs (and,
// for a hardware-instanced mesh, the largest scale among its instance matrices, measured from
// each instance's origin): rescaling afterwards keeps the old distances until
// updateRenderLodDistances works them out again, which simplifies nothing. A level keeps its
// source's clipping planes and render style. A mesh instance that already has a limiting
// visibility range (a hand-made level, or a call before) is left alone, as are splats,
// particles, storage draws and screen-space instances. A level's instance is batched by no batch
// group (an instance with a visibility range never is).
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
        /// The mesh instances it gave levels to (whose ranges it set), and the levels it added,
        /// which the component owns.
        std::vector<MeshInstance*> sources;
        std::vector<MeshInstance*> levels;
        /// The level number of each of `levels` (1 the first after its source), and the index
        /// in `sources` of the source it is a level of.
        std::vector<int> levelNumbers;
        std::vector<int> levelSources;
        /// Each source's chain errors ([0] the source's own, 0), what updateRenderLodDistances
        /// works the distances out from again.
        std::vector<std::vector<float>> errors;
    };

    /**
     * Gives the mesh instances of `render` generated levels of detail. `cache`, when given,
     * shares the chains between components drawing the same mesh (MeshLodCache). An instance
     * whose mesh yields no level keeps drawing as before.
     */
    RenderLods generateRenderLods(RenderComponent& render, const RenderLodOptions& options = {},
        MeshLodCache* cache = nullptr);

    /**
     * Works the switch distances of `lods` out again for `options`, at the scale each source's
     * node (and instances) are drawn at now: for a rescaled entity, another field of view or
     * viewport height, or another pixel error. Nothing is simplified again; only the visibility
     * ranges change. Instances no longer in `render` are left alone.
     */
    void updateRenderLodDistances(RenderComponent& render, const RenderLods& lods, const LodDistanceOptions& options);

    /// Undoes generateRenderLods: removes the levels it added and gives the sources back an
    /// unlimited range.
    void removeRenderLods(RenderComponent& render, const RenderLods& lods);
}

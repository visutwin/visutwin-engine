// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// Levels of detail generated from a mesh by simplification (meshoptimizer's edge-collapse
// simplifier), and the camera distances at which each level may stand in for the one before.
//
// A level is a new INDEX buffer over the source mesh's own vertex buffer: no vertex is copied,
// so every vertex attribute, a skin, morph targets and a lightmap's UV1 work on every level
// unchanged, and a level costs only its indices. Each level is simplified from the source
// (not from the level before), with a target triangle count of `reduction` to the power of its
// number, and keeps the error the simplifier reports: the farthest the surface moved, in the
// mesh's own units. A level that removes too little, or would move the surface more than
// `maxError` of the mesh's size, ends the chain.
//
// The switch distances follow from the errors: a level may be drawn from the distance at
// which its error projects to `pixelError` pixels on screen, plus the radius of the mesh's
// bounds (a visibility range is measured to the bounds' centre, and the surface can be that
// much nearer). Neighbouring levels crossfade over a band just beyond each switch, so a level
// is never drawn where its error would show more than `pixelError` pixels.
//
// DEVIATION: no upstream counterpart; upstream has no mesh simplification.
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "scene/visibilityRange.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Mesh;

    struct MeshLodOptions
    {
        /// Levels made beyond the source, at most.
        int maxLevels = 4;
        /// Each level's target triangle count as a fraction of the level before's (0.05-0.95).
        float reduction = 0.5f;
        /// A level is made only while it keeps at most this fraction of the triangles of the
        /// level before: one that removes less is not worth its draw (clamped to 0-0.99, so a
        /// level always removes something).
        float minReduction = 0.85f;
        /// The most a level may move the surface, as a fraction of the mesh's size (the
        /// simplifier's relative error, 0 or more). Bounds the last level.
        float maxError = 0.1f;
        /// Weight of the vertex NORMALS in the simplifier's error (0: positions alone). Without
        /// it a vertex whose normal disagrees with its neighbours' (a scan has many) is kept as
        /// readily as any, and the larger triangles fanned onto it spread its normal into a
        /// visible blotch; with it such a vertex is collapsed away first (the Stanford dragon's
        /// first level shows dozens of blotches at 0 and none at 0.5). The error then includes
        /// the normals' deviation, which puts each switch a little farther away.
        float normalWeight = 0.5f;
        /// Removes small disconnected parts of the mesh whose removal stays within the error
        /// (meshopt_SimplifyPrune): bolts and rivets vanish from the far levels.
        bool prune = false;
        /// Keeps the vertices of open borders where they are (meshopt_SimplifyLockBorder), for
        /// tiles of a larger surface whose neighbours are simplified on their own.
        bool lockBorder = false;

        bool operator==(const MeshLodOptions&) const = default;
    };

    /// One level's indices into the source vertices and the error the simplifier reported.
    struct MeshLodIndices
    {
        std::vector<uint32_t> indices;
        /// The simplifier's error, in the mesh's own units: how far the kept vertices lie from the
        /// planes of the faces they replace (meshoptimizer's quadric error). The surface between
        /// them can deviate more (LodDistanceOptions::errorScale).
        float error = 0.0f;
    };

    /**
     * Simplifies a triangle list into a chain of levels: [0] is the source itself (error 0),
     * then up to `options.maxLevels` levels, each with fewer triangles and a larger error than
     * the one before. `positions` holds `vertexCount` float3 positions `positionStride` bytes
     * apart, `normals` (may be null) float3 normals `normalStride` bytes apart; both strides
     * are multiples of 4 from 12 to 256 and both arrays 4-byte aligned (the simplifier's
     * contract; generateMeshLods repacks a stream that is not). `indices` are triangles into
     * them. Pure: what generateMeshLods runs, held by tests/meshLodTests.cpp.
     */
    std::vector<MeshLodIndices> simplifyLodChain(const float* positions, size_t positionStride, const float* normals,
        size_t normalStride, size_t vertexCount, const std::vector<uint32_t>& indices, const MeshLodOptions& options);

    /// A mesh's chain: the levels' meshes ([0] the source) and their errors.
    struct MeshLodChain
    {
        std::vector<std::shared_ptr<Mesh>> meshes;
        std::vector<float> errors;
        std::vector<int> triangleCounts;

        [[nodiscard]] size_t levelCount() const { return meshes.size(); }
    };

    /**
     * The chain of `source`, which must be an indexed or non-indexed triangle list with float3
     * positions and its vertex and index data on the CPU (VertexBuffer::storage). Each level's
     * mesh shares the source's vertex buffer and bounds, with an index buffer of its own in the
     * source's index format (32-bit where the vertex count needs it). Returns a chain of the
     * source alone, with a warning, for a mesh that cannot be simplified.
     */
    MeshLodChain generateMeshLods(GraphicsDevice* device, const std::shared_ptr<Mesh>& source,
        const MeshLodOptions& options = {});

    /// Generated chains kept by the SOURCE mesh's id (Mesh::id, never reused) and the options
    /// they were made with, so that many entities drawing one mesh share one chain per set of
    /// options. The cache holds the LEVELS only, never the source: a source may be borrowed (a
    /// primitive's mesh is its components'), and a cache outliving it must not keep a pointer
    /// to it. chainFor hands the chain back with `source` as its [0]. The caller keeps the cache
    /// as long as it wants the sharing, and erases a mesh's chains when it unloads the mesh.
    class MeshLodCache
    {
    public:
        MeshLodChain chainFor(GraphicsDevice* device, const std::shared_ptr<Mesh>& source,
            const MeshLodOptions& options);
        /// Forgets every chain of the mesh with this id; the levels live on in the instances
        /// still drawing them.
        void erase(uint32_t meshId) { _chains.erase(meshId); }
        void clear() { _chains.clear(); }
        /// The chains held, one per (mesh, options).
        [[nodiscard]] size_t size() const;

    private:
        struct Entry
        {
            MeshLodOptions options;
            MeshLodChain levels;    // meshes[0] is null: the source is not kept
        };
        std::unordered_map<uint32_t, std::vector<Entry>> _chains;
    };

    struct LodDistanceOptions
    {
        /// How far a level may move the surface on screen, in pixels, where it takes over.
        float pixelError = 1.0f;
        /// The camera's vertical field of view (clamped to 0.01-179.9 degrees) and the
        /// viewport's height in pixels the distances are worked out for.
        float verticalFovDegrees = 45.0f;
        float viewportHeight = 1080.0f;
        /// The crossfade band beyond each switch, as a fraction of the switch distance; 0 is a
        /// hard switch.
        float band = 0.15f;
        /// What a level's error is multiplied by before it is projected. The simplifier's error
        /// is how far the kept vertices are from the planes of the faces they replace; the
        /// surface BETWEEN them can sink further: on a dense sphere the deepest point of a level
        /// lies up to 1.8 times the reported error from the source (tests/meshLodTests.cpp).
        float errorScale = 2.0f;
    };

    /**
     * The visibility ranges of a chain's levels drawn at `worldScale` (the largest axis scale
     * of the node) with bounds of radius `boundsRadius` (mesh units): level 0 from 0, each level
     * fading in where the one before fades out, the last drawn to infinity. A switch distance
     * that would fall inside the band before it is pushed out of it: a level is then drawn
     * longer, never sooner. Every switch is above 0, even for errors and a radius of 0, so
     * every level's range limits() and a second generateRenderLods leaves it alone.
     */
    std::vector<VisibilityRange> lodVisibilityRanges(const std::vector<float>& errors, float worldScale,
        float boundsRadius, const LodDistanceOptions& options);
}

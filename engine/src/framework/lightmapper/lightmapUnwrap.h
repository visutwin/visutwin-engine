// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.12.2026
//
// Lightmap UVs for a mesh that has none: its triangles grouped into nearly flat charts, each
// projected onto its own plane at one texel density and packed into a square atlas with a gutter
// between charts. The result goes in UV1, which both lightmap bakers rasterise.
//
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "core/math/vector3.h"
#include "framework/parsers/packedVertex.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Mesh;
    class RenderComponent;

    struct LightmapUnwrapOptions
    {
        /// Side of the square atlas, in texels.
        int resolution = 1024;
        /// Empty texels kept around every chart; two charts are at least twice this apart.
        int padding = 4;
        /// Texels per unit of length; zero takes the largest density that fits the atlas. A
        /// density that does not fit falls back to the fit (`LightmapUnwrap::fitted`).
        float texelsPerUnit = 0.0f;
        /// A chart narrower than this many texels is widened to it along that axis alone, past
        /// `maxStretch`: a part thinner than a texel would otherwise cover no texel centre and bake
        /// nothing.
        float minChartTexels = 2.0f;
        /// Scale the lengths are measured under: the node's world scale, so that a stretched
        /// mesh gets texels in proportion to what is seen.
        Vector3 scale{1.0f, 1.0f, 1.0f};
        /// Largest ratio of a triangle's longest to shortest stretch in the atlas. Also bounds how
        /// far a chart's faces turn from its first one (a cone of acos(1 / maxStretch)).
        float maxStretch = 1.5f;
        /// Largest ratio between a triangle's texel density and its chart's mean, either way.
        float maxAreaRatio = 2.0f;
    };

    struct LightmapUnwrap
    {
        /// A chart's cell of the atlas in texels, its gutter included.
        struct Chart
        {
            int x = 0;
            int y = 0;
            int width = 0;
            int height = 0;
        };

        /// The source vertices with UV1 written, split where charts meet.
        std::vector<PackedVertex> vertices;
        /// The source triangles in their order, over `vertices`.
        std::vector<uint32_t> indices;
        /// For each of `vertices`, the source vertex it copies.
        std::vector<uint32_t> sourceVertex;
        /// For each triangle its chart, or -1 for one left out of the atlas.
        std::vector<int32_t> faceChart;
        std::vector<Chart> charts;
        /// The density the atlas was packed at.
        float texelsPerUnit = 0.0f;
        /// True when the density was fitted to the atlas rather than taken from the options.
        bool fitted = false;
        /// Triangles with no area (in space or after rounding to the atlas): all three corners
        /// share one UV of a neighbouring chart, so they sample its lighting.
        int excludedFaces = 0;
    };

    /**
     * Unwraps a triangle list (`indices` empty: every three vertices are a triangle). Vertices at
     * the same position are one point of the surface, whatever their other attributes. Returns
     * nothing when the charts cannot fit: raise the resolution or lower the padding.
     */
    std::optional<LightmapUnwrap> unwrapLightmapUvs(std::span<const PackedVertex> vertices,
        std::span<const uint32_t> indices, const LightmapUnwrapOptions& options = {});

    /// The packed vertices and triangle indices of a mesh from its CPU storage; false when it is
    /// not a packed-layout triangle list or keeps no storage.
    bool readPackedTriangles(const Mesh& mesh, std::vector<PackedVertex>& vertices, std::vector<uint32_t>& indices);

    /// readPackedTriangles that also takes the packed layout followed by one vertex colour (four
    /// floats, or four normalized bytes), returned as stored; `colors` is empty when the mesh has none.
    bool readPackedTrianglesAndColors(const Mesh& mesh, std::vector<PackedVertex>& vertices,
        std::vector<uint32_t>& indices, std::vector<std::array<float, 4>>& colors);

    /**
     * A copy of `mesh` with unwrapped UV1, or nullptr when it is not a packed-layout triangle list
     * with its CPU storage kept, or does not fit. Unwrap BEFORE generating levels of detail: the
     * copy has more vertices than the source. Skins and morph targets are not carried over.
     */
    std::shared_ptr<Mesh> unwrapLightmapMesh(GraphicsDevice& device, const Mesh& mesh,
        const LightmapUnwrapOptions& options = {}, LightmapUnwrap* unwrap = nullptr);

    /**
     * Gives each static mesh instance of the component an unwrapped copy of its mesh in its place
     * (same material, node and settings), measured under its node's world scale; `options.scale` is
     * ignored. Skinned, morphed and hardware-instanced instances are left alone, as is one whose
     * mesh does not unwrap. Returns how many were replaced: pointers to those are stale, so collect
     * bake targets afterwards. Bake at `options.resolution` for the gutter to be `padding` texels.
     */
    int unwrapRenderLightmapUvs(GraphicsDevice& device, RenderComponent& render,
        const LightmapUnwrapOptions& options = {});
}

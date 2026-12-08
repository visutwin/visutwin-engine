// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.12.2026
//
// What a baked lightmap needs at the borders of its charts, on CPU pixels so that both bakers and
// the unit tests share it:
//   seam stitch   where a smooth surface is cut into two charts, filtering reads different texels
//                 on the two sides and the cut shows; the texels round each cut are adjusted until
//                 both sides filter to the same value;
//   gutter fill   every texel outside the charts takes the values of the charts nearest to it, so
//                 neither filtering at a chart's edge nor a mip level reads an empty texel.
// Stitch first: the fill keeps what the stitch wrote.
//
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "framework/parsers/packedVertex.h"

namespace visutwin::canvas
{
    /// RGBA float texels, row 0 at v = 0. A texel is COVERED (inside a chart) when its alpha is above zero.
    struct LightmapImage
    {
        int width = 0;
        int height = 0;
        std::vector<float> rgba;   // width * height * 4

        [[nodiscard]] bool valid() const
        {
            return width > 0 && height > 0 && rgba.size() == static_cast<size_t>(width) * height * 4;
        }
    };

    /// One mesh edge that lies at two places of the atlas: `a`-`b` on one side, `c`-`d` on the
    /// other, `a` and `c` the same point of the surface, as are `b` and `d`.
    struct LightmapSeam
    {
        std::array<float, 2> a{};
        std::array<float, 2> b{};
        std::array<float, 2> c{};
        std::array<float, 2> d{};
    };

    struct LightmapStitchOptions
    {
        /// Constraints per texel of seam length.
        float samplesPerTexel = 2.0f;
        /// How strongly a covered texel, and one outside the charts, keeps its value against the
        /// seams (whose constraints weigh 1): the gutter gives way first.
        float coveredWeight = 0.02f;
        float paddingWeight = 0.002f;
        int iterations = 64;
    };

    /**
     * The seams of a UV1 atlas: edges two triangles share in space (vertices at the same position)
     * whose ends lie at different UV1 on the two sides, with the vertex normals of the two sides
     * within `normalCosine` at both ends, so that a hard edge is left as it is (0.9: about 26
     * degrees). `indices` empty: every three vertices are a triangle. Triangles with no area in the
     * atlas are skipped.
     */
    std::vector<LightmapSeam> findLightmapSeams(std::span<const PackedVertex> vertices,
        std::span<const uint32_t> indices, float normalCosine = 0.9f);

    /**
     * Stitches the seams: a least-squares solve over the texels the seams' bilinear samples read.
     * Each ends within the range its seams sampled on both sides, so conflicting seams cannot push
     * it to an extreme. Texels the solve touched come out covered (alpha 1). Returns how many
     * texels were solved for.
     */
    int stitchLightmapSeams(LightmapImage& image, std::span<const LightmapSeam> seams,
        const LightmapStitchOptions& options = {});

    /**
     * Fills every texel that is not covered from the covered ones (push-pull over halved levels),
     * leaving its alpha zero; covered texels are untouched. An image with nothing covered is left alone.
     */
    void fillLightmapGutters(LightmapImage& image);
}

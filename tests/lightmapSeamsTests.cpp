// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.12.2026
//
// The lightmap seam stitch and gutter fill (lightmapSeams.h): which edges are seams, that a
// stitched seam filters to the same value from both sides while texels away from it keep theirs,
// and that the fill leaves no empty texel and no covered one changed.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "framework/lightmapper/lightmapSeams.h"
#include "framework/lightmapper/lightmapUnwrap.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    PackedVertex vertex(const float x, const float y, const float z, const float u1, const float v1,
        const float nx = 0.0f, const float ny = 0.0f, const float nz = 1.0f)
    {
        PackedVertex v{};
        v.px = x;
        v.py = y;
        v.pz = z;
        v.nx = nx;
        v.ny = ny;
        v.nz = nz;
        v.u1 = u1;
        v.v1 = v1;
        return v;
    }

    struct Soup
    {
        std::vector<PackedVertex> vertices;
        std::vector<uint32_t> indices;
    };

    /// Two unit quads side by side in the z = 0 plane, sharing the edge x = 1, each in its own
    /// island of the atlas: the left at u 0.1..0.4, the right at u 0.6..0.9 (both v 0.1..0.4), so
    /// the shared edge lies at u = 0.4 on one side and u = 0.6 on the other. `rightNormalX` leans
    /// the right quad's normals, for the hard-edge case.
    Soup makeTwoQuads(const float rightNormalX = 0.0f)
    {
        Soup soup;
        soup.vertices = {
            vertex(0.0f, 0.0f, 0.0f, 0.1f, 0.1f), vertex(1.0f, 0.0f, 0.0f, 0.4f, 0.1f),
            vertex(1.0f, 1.0f, 0.0f, 0.4f, 0.4f), vertex(0.0f, 1.0f, 0.0f, 0.1f, 0.4f),
            vertex(1.0f, 0.0f, 0.0f, 0.6f, 0.1f, rightNormalX), vertex(2.0f, 0.0f, 0.0f, 0.9f, 0.1f, rightNormalX),
            vertex(2.0f, 1.0f, 0.0f, 0.9f, 0.4f, rightNormalX), vertex(1.0f, 1.0f, 0.0f, 0.6f, 0.4f, rightNormalX),
        };
        soup.indices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        return soup;
    }

    LightmapImage makeImage(const int width, const int height)
    {
        LightmapImage image;
        image.width = width;
        image.height = height;
        image.rgba.assign(static_cast<size_t>(width) * height * 4, 0.0f);
        return image;
    }

    float& texel(LightmapImage& image, const int x, const int y, const int channel)
    {
        return image.rgba[(static_cast<size_t>(y) * image.width + x) * 4 + channel];
    }

    /// Bilinear sample of one channel, texel centres at half-integers, clamped: what a sampler reads.
    float sample(const LightmapImage& image, const float u, const float v, const int channel)
    {
        const float fx = u * image.width - 0.5f;
        const float fy = v * image.height - 0.5f;
        const int x0 = static_cast<int>(std::floor(fx));
        const int y0 = static_cast<int>(std::floor(fy));
        const float tx = fx - x0;
        const float ty = fy - y0;
        const auto at = [&](const int x, const int y) {
            const int cx = std::clamp(x, 0, image.width - 1);
            const int cy = std::clamp(y, 0, image.height - 1);
            return image.rgba[(static_cast<size_t>(cy) * image.width + cx) * 4 + channel];
        };
        return (at(x0, y0) * (1 - tx) + at(x0 + 1, y0) * tx) * (1 - ty) + (at(x0, y0 + 1) * (1 - tx) + at(x0 + 1, y0 + 1) * tx) * ty;
    }

    /// Paints the two islands of makeTwoQuads: texels whose centre is inside one get its colour.
    void paintIslands(LightmapImage& image, const std::array<float, 3>& left, const std::array<float, 3>& right)
    {
        for (int y = 0; y < image.height; ++y) {
            for (int x = 0; x < image.width; ++x) {
                const float u = (x + 0.5f) / image.width;
                const float v = (y + 0.5f) / image.height;
                if (v < 0.1f || v > 0.4f) {
                    continue;
                }
                const bool inLeft = u >= 0.1f && u <= 0.4f;
                const bool inRight = u >= 0.6f && u <= 0.9f;
                if (inLeft || inRight) {
                    for (int c = 0; c < 3; ++c) {
                        texel(image, x, y, c) = inLeft ? left[c] : right[c];
                    }
                    texel(image, x, y, 3) = 1.0f;
                }
            }
        }
    }

    float worstSeamStep(const LightmapImage& image)
    {
        float worst = 0.0f;
        for (int i = 0; i <= 20; ++i) {
            const float v = 0.12f + 0.26f * i / 20.0f;
            for (int c = 0; c < 3; ++c) {
                worst = std::max(worst, std::abs(sample(image, 0.4f, v, c) - sample(image, 0.6f, v, c)));
            }
        }
        return worst;
    }

    void testFindSeams()
    {
        const Soup quads = makeTwoQuads();
        const auto seams = findLightmapSeams(quads.vertices, quads.indices);
        if (check(seams.size() == 1, "two islands sharing an edge have one seam")) {
            const LightmapSeam& s = seams[0];
            // a-c and b-d are the same points: the same v, u 0.4 on one side and 0.6 on the other.
            const bool paired = s.a[1] == s.c[1] && s.b[1] == s.d[1] && s.a[1] != s.b[1] &&
                std::abs(std::abs(s.a[0] - s.c[0]) - 0.2f) < 1e-6f && std::abs(std::abs(s.b[0] - s.d[0]) - 0.2f) < 1e-6f;
            check(paired, "the seam pairs each end with itself on the other side");
        }

        // The interior diagonals are shared edges with the same UVs on both sides: not seams. A
        // normal leaning 45 degrees on one side makes the shared edge a hard one.
        const Soup hard = makeTwoQuads(1.0f);
        check(findLightmapSeams(hard.vertices, hard.indices).empty(), "a hard edge is not stitched");
        check(findLightmapSeams(hard.vertices, hard.indices, 0.5f).size() == 1, "the normal threshold decides it");

        // Unindexed input.
        std::vector<PackedVertex> flat;
        for (const uint32_t i : quads.indices) {
            flat.push_back(quads.vertices[i]);
        }
        check(findLightmapSeams(flat, {}).size() == 1, "unindexed triangles find the same seam");

        // A triangle collapsed in the atlas (an excluded one of the unwrap) makes no seam.
        Soup collapsed = quads;
        for (const uint32_t i : {4u, 5u, 6u, 7u}) {
            collapsed.vertices[i].u1 = 0.5f;
            collapsed.vertices[i].v1 = 0.5f;
        }
        check(findLightmapSeams(collapsed.vertices, collapsed.indices).empty(), "triangles with no atlas area are skipped");

        // An unwrapped sphere is smooth everywhere, so every chart border is a seam.
        std::vector<PackedVertex> sphere;
        std::vector<uint32_t> sphereIndices;
        const int rings = 12, segments = 16;
        const float pi = 3.14159265f;
        for (int r = 0; r <= rings; ++r) {
            for (int s = 0; s < segments; ++s) {
                const float phi = pi * r / rings, theta = 2.0f * pi * s / segments;
                const float n[3] = {std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta)};
                sphere.push_back(vertex(n[0], n[1], n[2], 0.0f, 0.0f, n[0], n[1], n[2]));
            }
        }
        for (int r = 0; r < rings; ++r) {
            for (int s = 0; s < segments; ++s) {
                const uint32_t a = r * segments + s, b = r * segments + (s + 1) % segments;
                const uint32_t c = a + segments, d = b + segments;
                sphereIndices.insert(sphereIndices.end(), {a, b, c, b, d, c});
            }
        }
        LightmapUnwrapOptions unwrapOptions;
        unwrapOptions.resolution = 256;
        const auto unwrap = unwrapLightmapUvs(sphere, sphereIndices, unwrapOptions);
        if (check(unwrap.has_value() && unwrap->charts.size() > 1, "sphere: unwraps into several charts")) {
            const auto sphereSeams = findLightmapSeams(unwrap->vertices, unwrap->indices);
            check(sphereSeams.size() >= unwrap->charts.size(), "sphere: its chart borders are seams");
            bool apart = true;
            for (const LightmapSeam& s : sphereSeams) {
                apart = apart && (s.a != s.c || s.b != s.d);
            }
            check(apart, "sphere: every seam lies at two places of the atlas");
        }
    }

    void testStitch()
    {
        const Soup quads = makeTwoQuads();
        const auto seams = findLightmapSeams(quads.vertices, quads.indices);
        LightmapImage image = makeImage(64, 64);
        paintIslands(image, {0.4f, 0.2f, 1.5f}, {0.6f, 0.2f, 0.5f});
        const LightmapImage before = image;
        const float stepBefore = worstSeamStep(before);
        check(stepBefore > 0.15f, "unstitched: the two sides of the seam read different values");

        const int solved = stitchLightmapSeams(image, seams);
        check(solved > 0, "stitch: texels round the seam were solved for");
        const float stepAfter = worstSeamStep(image);
        check(stepAfter < 0.1f * stepBefore, "stitch: both sides filter to nearly the same value (" +
            std::to_string(stepBefore) + " -> " + std::to_string(stepAfter) + ")");

        bool farKept = true;
        bool bounded = true;
        bool finite = true;
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                const float u = (x + 0.5f) / 64.0f;
                // More than two texels from the seam's two places.
                const bool far = std::abs(u - 0.4f) > 3.0f / 64.0f && std::abs(u - 0.6f) > 3.0f / 64.0f;
                for (int c = 0; c < 4; ++c) {
                    const float value = image.rgba[(static_cast<size_t>(y) * 64 + x) * 4 + c];
                    finite = finite && std::isfinite(value);
                    if (far) {
                        farKept = farKept && value == before.rgba[(static_cast<size_t>(y) * 64 + x) * 4 + c];
                    }
                }
                // Red was 0.4 and 0.6, blue 1.5 and 0.5: nothing may leave those ranges.
                const float red = image.rgba[(static_cast<size_t>(y) * 64 + x) * 4];
                const float blue = image.rgba[(static_cast<size_t>(y) * 64 + x) * 4 + 2];
                if (image.rgba[(static_cast<size_t>(y) * 64 + x) * 4 + 3] > 0.0f) {
                    bounded = bounded && red >= 0.4f - 1e-4f && red <= 0.6f + 1e-4f && blue >= 0.5f - 1e-4f && blue <= 1.5f + 1e-4f;
                }
            }
        }
        check(finite, "stitch: every value finite");
        check(farKept, "stitch: texels away from the seam are untouched");
        check(bounded, "stitch: no texel leaves the range of the two sides");
        // Green is the same on both sides: already continuous, so it stays put.
        bool greenKept = true;
        for (size_t i = 0; i < image.rgba.size(); i += 4) {
            if (before.rgba[i + 3] > 0.0f) {
                greenKept = greenKept && std::abs(image.rgba[i + 1] - 0.2f) < 1e-4f;
            }
        }
        check(greenKept, "stitch: a channel that already agrees is not disturbed");

        LightmapImage untouched = before;
        check(stitchLightmapSeams(untouched, {}) == 0 && untouched.rgba == before.rgba, "stitch: no seams, no change");
    }

    void testFill()
    {
        for (const auto& [width, height] : {std::pair{64, 64}, std::pair{37, 21}, std::pair{1, 1}, std::pair{5, 1}}) {
            const std::string name = "fill " + std::to_string(width) + "x" + std::to_string(height);
            LightmapImage image = makeImage(width, height);
            float lo = 1e9f, hi = -1e9f;
            int covered = 0;
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const float dx = x - width * 0.5f, dy = y - height * 0.5f;
                    if (dx * dx + dy * dy <= 0.09f * width * width + 0.5f) {
                        const float value = 0.25f + 0.5f * x / std::max(width, 1);
                        texel(image, x, y, 0) = value;
                        texel(image, x, y, 1) = 2.0f * value;
                        texel(image, x, y, 2) = 3.0f;
                        texel(image, x, y, 3) = 5.0f;   // an accumulated coverage count
                        lo = std::min(lo, value);
                        hi = std::max(hi, value);
                        ++covered;
                    }
                }
            }
            const LightmapImage before = image;
            fillLightmapGutters(image);
            bool coveredKept = true, filled = true, alphaZero = true;
            for (size_t i = 0; i < image.rgba.size(); i += 4) {
                if (before.rgba[i + 3] > 0.0f) {
                    coveredKept = coveredKept && std::equal(image.rgba.begin() + i, image.rgba.begin() + i + 4, before.rgba.begin() + i);
                } else {
                    // Averages and interpolations of covered values stay within their range.
                    filled = filled && image.rgba[i] >= lo - 1e-4f && image.rgba[i] <= hi + 1e-4f &&
                        std::abs(image.rgba[i + 1] - 2.0f * image.rgba[i]) < 1e-3f && std::abs(image.rgba[i + 2] - 3.0f) < 1e-4f;
                    alphaZero = alphaZero && image.rgba[i + 3] == 0.0f;
                }
            }
            check(covered > 0, name + ": the pattern covers something");
            check(coveredKept, name + ": covered texels untouched");
            check(filled, name + ": every empty texel filled from the covered ones");
            check(alphaZero, name + ": filled texels stay marked uncovered");
        }

        // A filled texel next to a chart takes that chart's value, not a far one's.
        LightmapImage two = makeImage(64, 64);
        paintIslands(two, {1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f});
        fillLightmapGutters(two);
        const int row = static_cast<int>(0.25f * 64.0f);
        check(texel(two, static_cast<int>(0.1f * 64.0f) - 1, row, 0) > 0.9f, "fill: the gutter beside the bright chart is bright");
        check(texel(two, static_cast<int>(0.9f * 64.0f) + 1, row, 0) < 0.1f, "fill: the gutter beside the dark chart is dark");

        LightmapImage empty = makeImage(8, 8);
        fillLightmapGutters(empty);
        check(std::all_of(empty.rgba.begin(), empty.rgba.end(), [](const float v) { return v == 0.0f; }),
            "fill: nothing covered, nothing changed");
    }
}

int main()
{
    testFindSeams();
    testStitch();
    testFill();
    return finish("lightmap-seams");
}

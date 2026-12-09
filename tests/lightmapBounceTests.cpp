// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.12.2026
//
// Lightmap bounces (lightmapBounce.h) against what radiosity says they must be: inside a closed
// box lit uniformly, every bounce adds the albedo's power exactly; under a lit square, the light
// gathered at a point is the square's albedo times the analytic point-to-rectangle view factor;
// light from behind a surface, or from nothing, adds nothing.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "framework/lightmapper/lightmapBounce.h"
#include "framework/lightmapper/lightmapUnwrap.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    constexpr double kPi = 3.14159265358979323846;

    LightmapImage uniformImage(const int size, const float value)
    {
        LightmapImage image;
        image.width = size;
        image.height = size;
        image.rgba.assign(static_cast<size_t>(size) * size * 4, value);
        for (size_t i = 3; i < image.rgba.size(); i += 4) {
            image.rgba[i] = 1.0f;
        }
        return image;
    }

    PackedVertex packed(const float x, const float y, const float z, const float nx, const float ny, const float nz)
    {
        PackedVertex v{};
        v.px = x;
        v.py = y;
        v.pz = z;
        v.nx = nx;
        v.ny = ny;
        v.nz = nz;
        return v;
    }

    /// A cube seen from INSIDE: faces wound to face inward, unwrapped into one atlas.
    LightmapBounceSurface insideCube(LightmapImage& image, const std::array<float, 3>& albedo)
    {
        std::vector<PackedVertex> vertices;
        std::vector<uint32_t> indices;
        for (int axis = 0; axis < 3; ++axis) {
            for (int side = -1; side <= 1; side += 2) {
                const int a1 = (axis + 1) % 3, a2 = (axis + 2) % 3;
                const auto base = static_cast<uint32_t>(vertices.size());
                for (const auto& [s1, s2] : {std::pair{-1, -1}, std::pair{1, -1}, std::pair{1, 1}, std::pair{-1, 1}}) {
                    float p[3]{}, n[3]{};
                    p[axis] = static_cast<float>(side);
                    p[a1] = static_cast<float>(s1);
                    p[a2] = static_cast<float>(s2);
                    n[axis] = static_cast<float>(-side);
                    vertices.push_back(packed(p[0], p[1], p[2], n[0], n[1], n[2]));
                }
                // The outward winding reversed.
                if (side > 0) {
                    indices.insert(indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
                } else {
                    indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
                }
            }
        }
        LightmapUnwrapOptions options;
        options.resolution = image.width;
        options.padding = 2;
        const auto unwrap = unwrapLightmapUvs(vertices, indices, options);
        LightmapBounceSurface surface;
        surface.albedo = albedo;
        surface.lightmap = &image;
        if (!unwrap) {
            return surface;
        }
        for (const PackedVertex& v : unwrap->vertices) {
            surface.positions.emplace_back(v.px, v.py, v.pz);
            surface.normals.emplace_back(v.nx, v.ny, v.nz);
            surface.uv1.push_back({v.u1, v.v1});
        }
        surface.indices = unwrap->indices;
        return surface;
    }

    /// A square of side `side` centred on the z axis at height z, facing +z or -z, its UV1 the
    /// square mapped onto [0.1, 0.9] of the atlas.
    LightmapBounceSurface square(LightmapImage& image, const float side, const float z, const bool facingUp,
        const std::array<float, 3>& albedo)
    {
        LightmapBounceSurface surface;
        const float h = side * 0.5f;
        const float n = facingUp ? 1.0f : -1.0f;
        for (const auto& [x, y] : {std::pair{-h, -h}, std::pair{h, -h}, std::pair{h, h}, std::pair{-h, h}}) {
            surface.positions.emplace_back(x, y, z);
            surface.normals.emplace_back(0.0f, 0.0f, n);
            surface.uv1.push_back({0.1f + 0.8f * (x + h) / side, 0.1f + 0.8f * (y + h) / side});
        }
        surface.indices = facingUp ? std::vector<uint32_t>{0, 1, 2, 0, 2, 3} : std::vector<uint32_t>{0, 2, 1, 0, 3, 2};
        surface.albedo = albedo;
        surface.lightmap = &image;
        return surface;
    }

    /// The view factor from a point to a rectangle in a parallel plane at distance c, with one
    /// corner straight above the point and sides a and b.
    double cornerViewFactor(const double a, const double b, const double c)
    {
        const double x = a / c, y = b / c;
        const double sx = std::sqrt(1.0 + x * x), sy = std::sqrt(1.0 + y * y);
        return (x / sx * std::atan(y / sx) + y / sy * std::atan(x / sy)) / (2.0 * kPi);
    }

    /// The same to a square of side s centred above the point's origin, from (px, py) under it.
    double squareViewFactor(const double s, const double c, const double px, const double py)
    {
        const double h = s * 0.5;
        return cornerViewFactor(h - px, h - py, c) + cornerViewFactor(h - px, h + py, c) +
            cornerViewFactor(h + px, h - py, c) + cornerViewFactor(h + px, h + py, c);
    }

    void testClosedBox()
    {
        const std::array<float, 3> albedo{0.5f, 0.25f, 0.8f};
        for (const int bounces : {1, 3}) {
            const std::string name = "closed box, " + std::to_string(bounces) + " bounce(s)";
            LightmapImage image = uniformImage(64, 1.0f);
            LightmapBounceSurface surface = insideCube(image, albedo);
            if (!check(!surface.indices.empty(), name + ": the cube unwraps")) {
                return;
            }
            LightmapBounceOptions options;
            options.bounces = bounces;
            options.samples = 32;
            const LightmapBounceStats stats = addLightmapBounces({&surface, 1}, options);
            check(stats.texels > 64 * 64 / 4 && stats.rays == stats.texels * 32 * bounces, name + ": texels gathered");
            // Every ray sees the inside, lit 1, so each bounce adds the albedo's next power.
            std::array<float, 3> expected{};
            for (size_t c = 0; c < 3; ++c) {
                float power = 1.0f;
                expected[c] = 1.0f;
                for (int b = 0; b < bounces; ++b) {
                    power *= albedo[c];
                    expected[c] += power;
                }
            }
            size_t off = 0;
            for (size_t i = 0; i < image.rgba.size(); i += 4) {
                for (size_t c = 0; c < 3; ++c) {
                    off += std::abs(image.rgba[i + c] - expected[c]) > 2e-3f ? 1 : 0;
                }
            }
            check(off <= image.rgba.size() / 4 / 1000, name + ": every texel holds the sum of the albedo's powers (" +
                std::to_string(off) + " off)");
        }
    }

    void testViewFactor()
    {
        constexpr float kSide = 2.0f;
        constexpr float kHeight = 1.0f;
        constexpr int kSize = 32;
        for (const int filter : {0, 2}) {
            const std::string name = std::string("lit square overhead, filter ") + std::to_string(filter);
            LightmapImage lit = uniformImage(kSize, 1.0f);
            LightmapImage dark = uniformImage(kSize, 0.0f);
            std::array<LightmapBounceSurface, 2> surfaces{square(lit, kSide, kHeight, false, {0.5f, 0.5f, 0.5f}),
                square(dark, kSide, 0.0f, true, {0.3f, 0.3f, 0.3f})};
            LightmapBounceOptions options;
            options.samples = 2048;
            options.filterRadius = filter;
            addLightmapBounces(surfaces, options);

            double error = 0.0;
            double worst = 0.0;
            int n = 0;
            for (int y = 0; y < kSize; ++y) {
                for (int x = 0; x < kSize; ++x) {
                    const double u = (x + 0.5) / kSize, v = (y + 0.5) / kSize;
                    // Texels well inside the square, clear of its edge's partial texels.
                    if (u < 0.15 || u > 0.85 || v < 0.15 || v > 0.85) {
                        continue;
                    }
                    const double px = (u - 0.1) / 0.8 * kSide - kSide * 0.5;
                    const double py = (v - 0.1) / 0.8 * kSide - kSide * 0.5;
                    const double expected = 0.5 * squareViewFactor(kSide, kHeight, px, py);
                    const double got = dark.rgba[(static_cast<size_t>(y) * kSize + x) * 4];
                    const double relative = std::abs(got - expected) / expected;
                    error += relative;
                    worst = std::max(worst, relative);
                    ++n;
                }
            }
            check(n > 300 && error / n < 0.02, name + ": albedo x view factor, mean error " + std::to_string(100.0 * error / n) + "%");
            check(worst < 0.08, name + ": worst texel within 8% (" + std::to_string(100.0 * worst) + "%)");
            bool litKept = true;
            for (size_t i = 0; i < lit.rgba.size(); ++i) {
                litKept = litKept && lit.rgba[i] == 1.0f;
            }
            check(litKept, name + ": the square sees only a dark floor, so it gains nothing");
        }

        // The same square facing away: the floor sees its back.
        LightmapImage lit = uniformImage(kSize, 1.0f);
        LightmapImage dark = uniformImage(kSize, 0.0f);
        std::array<LightmapBounceSurface, 2> surfaces{square(lit, kSide, kHeight, true, {1.0f, 1.0f, 1.0f}),
            square(dark, kSide, 0.0f, true, {1.0f, 1.0f, 1.0f})};
        addLightmapBounces(surfaces);
        check(std::all_of(dark.rgba.begin(), dark.rgba.end(), [&](const float value) { return value == 0.0f || value == 1.0f; }) &&
                dark.rgba[(static_cast<size_t>(kSize / 2) * kSize + kSize / 2) * 4] == 0.0f,
            "the back of a lit square adds nothing");
    }

    void testNothingSeen()
    {
        LightmapImage image = uniformImage(16, 0.7f);
        LightmapBounceSurface alone = square(image, 1.0f, 0.0f, true, {1.0f, 1.0f, 1.0f});
        const LightmapImage before = image;
        addLightmapBounces({&alone, 1});
        check(image.rgba == before.rgba, "a surface that sees nothing gains nothing");

        LightmapBounceOptions none;
        none.bounces = 0;
        check(addLightmapBounces({&alone, 1}, none).texels == 0, "zero bounces do nothing");
    }

    void testDeterminism()
    {
        std::array<LightmapImage, 2> results;
        for (size_t run = 0; run < 2; ++run) {
            LightmapImage image = uniformImage(48, 1.0f);
            // Not uniform, so the rays' order and threads could show.
            for (size_t i = 0; i < image.rgba.size(); i += 4) {
                image.rgba[i] = static_cast<float>((i / 4) % 7) * 0.1f;
            }
            LightmapBounceSurface surface = insideCube(image, {0.6f, 0.6f, 0.6f});
            LightmapBounceOptions options;
            options.bounces = 2;
            options.samples = 16;
            options.threads = run == 0 ? 1 : 8;
            addLightmapBounces({&surface, 1}, options);
            results[run] = image;
        }
        check(results[0].rgba == results[1].rgba, "one thread or eight, the same result bit for bit");
    }
}

int main()
{
    testClosedBox();
    testViewFactor();
    testNothingSeen();
    testDeterminism();
    return finish("lightmap-bounce");
}

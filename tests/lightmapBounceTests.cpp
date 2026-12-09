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
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/math/color.h"
#include "framework/lightmapper/lightmapBounce.h"
#include "framework/lightmapper/lightmapUnwrap.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/materials/standardMaterial.h"
#include "scene/mesh.h"
#include "support/check.h"
#include "support/stubDevice.h"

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

    /// The view factor to the rectangle [x0, x1] x [y0, y1] at height c from (px, py) under it:
    /// the corner factor is odd in both sides, so rectangles add and subtract by their corners.
    double rectangleViewFactor(const double x0, const double x1, const double y0, const double y1, const double c,
        const double px, const double py)
    {
        return cornerViewFactor(x1 - px, y1 - py, c) - cornerViewFactor(x0 - px, y1 - py, c) -
            cornerViewFactor(x1 - px, y0 - py, c) + cornerViewFactor(x0 - px, y0 - py, c);
    }

    void testAlbedoMapBuilder()
    {
        // 4x2 pixels: a black and a white column pair, then a grey row.
        std::vector<uint8_t> rgba;
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 4; ++x) {
                const uint8_t value = y == 0 ? (x < 2 ? 0 : 255) : 128;
                rgba.insert(rgba.end(), {value, value, value, 255});
            }
        }
        const LightmapAlbedoMap linear = makeLightmapAlbedoMap(4, 2, rgba, false, 4);
        check(linear.width == 4 && linear.height == 2 && near(linear.rgb[4 * 3 + 0], 128.0f / 255.0f, 1e-6f),
            "an albedo map under the size limit keeps its pixels");
        const float grey = std::pow((128.0f / 255.0f + 0.055f) / 1.055f, 2.4f);
        const LightmapAlbedoMap halved = makeLightmapAlbedoMap(4, 2, rgba, true, 2);
        check(halved.width == 2 && halved.height == 2 && halved.rgb[0] == 0.0f && halved.rgb[3] == 1.0f &&
                near(halved.rgb[6], grey, 1e-5f),
            "each side is box-filtered down to the size limit on its own");
        const LightmapAlbedoMap single = makeLightmapAlbedoMap(4, 2, rgba, true, 1);
        check(single.width == 1 && single.height == 1 && near(single.rgb[0], (2.0f + 4.0f * grey) / 8.0f, 1e-5f),
            "the box filter averages sRGB-decoded values in linear light");
        check(!makeLightmapAlbedoMap(4, 2, std::span<const uint8_t>(rgba).first(8), false).valid(),
            "too few pixels give no map");
    }

    void testAlbedoMaps()
    {
        // A closed box whose map is a uniform 0.5 over a white albedo: the same as albedo 0.5.
        {
            LightmapImage image = uniformImage(64, 1.0f);
            LightmapBounceSurface surface = insideCube(image, {1.0f, 1.0f, 1.0f});
            auto map = std::make_shared<LightmapAlbedoMap>();
            map->width = 3;
            map->height = 5;
            map->rgb.assign(3 * 5 * 3, 0.5f);
            surface.albedoMap = map;
            for (const Vector3& p : surface.positions) {
                surface.albedoUv.push_back({p.getX() * 3.7f, p.getZ() * -2.1f});   // repeating, negative too
            }
            LightmapBounceOptions options;
            options.samples = 16;
            addLightmapBounces({&surface, 1}, options);
            const bool exact = std::all_of(image.rgba.begin(), image.rgba.end(),
                [](const float value) { return std::abs(value - 1.5f) < 2e-3f || value == 1.0f; }) &&
                std::abs(image.rgba[(32 * 64 + 32) * 4] - 1.5f) < 2e-3f;
            check(exact, "a uniform albedo map multiplies the albedo");
        }

        // The lit square overhead, its map white on one half and black on the other: the floor
        // sees the white half's view factor alone.
        constexpr float kSide = 2.0f;
        constexpr float kHeight = 1.0f;
        constexpr int kSize = 32;
        LightmapImage lit = uniformImage(kSize, 1.0f);
        LightmapImage dark = uniformImage(kSize, 0.0f);
        std::array<LightmapBounceSurface, 2> surfaces{square(lit, kSide, kHeight, false, {0.8f, 0.8f, 0.8f}),
            square(dark, kSide, 0.0f, true, {0.3f, 0.3f, 0.3f})};
        auto map = std::make_shared<LightmapAlbedoMap>();
        map->width = 64;
        map->height = 64;
        map->rgb.assign(64 * 64 * 3, 0.0f);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 32; ++x) {
                for (int c = 0; c < 3; ++c) {
                    map->rgb[(static_cast<size_t>(y) * 64 + x) * 3 + c] = 1.0f;
                }
            }
        }
        surfaces[0].albedoMap = map;
        for (const Vector3& p : surfaces[0].positions) {
            // Clamped a hair inside, so the wrap's bilinear blend at u = 0 and 1 stays off the halves.
            surfaces[0].albedoUv.push_back({std::clamp((p.getX() + kSide * 0.5f) / kSide, 0.004f, 0.996f),
                (p.getY() + kSide * 0.5f) / kSide});
        }
        LightmapBounceOptions options;
        options.samples = 2048;
        options.filterRadius = 0;
        addLightmapBounces(surfaces, options);
        double error = 0.0;
        int n = 0;
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                const double u = (x + 0.5) / kSize, v = (y + 0.5) / kSize;
                if (u < 0.15 || u > 0.85 || v < 0.15 || v > 0.85) {
                    continue;
                }
                const double px = (u - 0.1) / 0.8 * kSide - kSide * 0.5;
                const double py = (v - 0.1) / 0.8 * kSide - kSide * 0.5;
                const double expected = 0.8 * rectangleViewFactor(-1.0, 0.0, -1.0, 1.0, kHeight, px, py);
                error += std::abs(dark.rgba[(static_cast<size_t>(y) * kSize + x) * 4] - expected) / expected;
                ++n;
            }
        }
        check(n > 300 && error / n < 0.03, "a half-black albedo map: the white half's view factor, mean error " +
            std::to_string(100.0 * error / n) + "%");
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

    /// One triangle whose vertices carry the colour `colors[i]` after the packed vertex, as four
    /// floats (stride 72) or four normalized bytes (stride 60); `colorOffset` moves the colour.
    std::shared_ptr<Mesh> coloredTriangle(StubGraphicsDevice& device, const std::array<std::array<float, 4>, 3>& colors,
        const bool bytes, const uint32_t colorOffset = sizeof(PackedVertex))
    {
        auto elements = VertexFormat::standardElements();
        elements.push_back({VertexSemantic::SEMANTIC_COLOR, bytes ? VertexDataType::TYPE_UINT8 : VertexDataType::TYPE_FLOAT32,
            4, colorOffset, bytes});
        const size_t stride = sizeof(PackedVertex) + (bytes ? 4 : 16);
        const auto format = std::make_shared<VertexFormat>(static_cast<int>(stride), std::move(elements), true, false);
        const std::array<PackedVertex, 3> vertices{packed(0, 0, 0, 0, 0, 1), packed(1, 0, 0, 0, 0, 1), packed(0, 1, 0, 0, 0, 1)};
        std::vector<uint8_t> data(stride * 3);
        for (size_t i = 0; i < 3; ++i) {
            uint8_t* vertex = data.data() + i * stride;
            std::memcpy(vertex, &vertices[i], sizeof(PackedVertex));
            if (bytes) {
                for (size_t k = 0; k < 4; ++k) {
                    vertex[sizeof(PackedVertex) + k] = static_cast<uint8_t>(colors[i][k] * 255.0f + 0.5f);
                }
            } else {
                std::memcpy(vertex + sizeof(PackedVertex), colors[i].data(), 16);
            }
        }
        VertexBufferOptions options;
        options.usage = BUFFER_STATIC;
        options.data = std::move(data);
        auto mesh = std::make_shared<Mesh>();
        mesh->setVertexBuffer(device.createVertexBuffer(format, 3, options));
        mesh->setIndexBuffer(device.createIndexBuffer(INDEXFORMAT_UINT16, 3, std::vector<uint8_t>{0, 0, 1, 0, 2, 0}), 0);
        Primitive primitive;
        primitive.type = PRIMITIVE_TRIANGLES;
        primitive.count = 3;
        primitive.indexed = true;
        mesh->setPrimitive(primitive, 0);
        return mesh;
    }

    void testVertexColors()
    {
        // Colours over a white albedo in the closed box: the same as that albedo.
        {
            const std::array<float, 3> tint{0.5f, 0.25f, 1.0f};
            LightmapImage image = uniformImage(64, 1.0f);
            LightmapBounceSurface surface = insideCube(image, {1.0f, 1.0f, 1.0f});
            surface.colors.assign(surface.positions.size(), tint);
            LightmapBounceOptions options;
            options.samples = 16;
            addLightmapBounces({&surface, 1}, options);
            size_t off = 0;
            for (size_t i = 0; i < image.rgba.size(); i += 4) {
                for (size_t c = 0; c < 3; ++c) {
                    off += image.rgba[i + c] != 1.0f && std::abs(image.rgba[i + c] - (1.0f + tint[c])) > 2e-3f ? 1 : 0;
                }
            }
            check(off == 0 && std::abs(image.rgba[(32 * 64 + 32) * 4 + 1] - 1.25f) < 2e-3f,
                "vertex colours multiply the albedo (" + std::to_string(off) + " off)");
        }

        StubGraphicsDevice device({.cpuBuffers = true, .keepIndexData = true});
        StandardMaterial material;
        material.setDiffuse(Color(1.0f, 1.0f, 1.0f, 1.0f));
        material.setUseMetalness(false);
        const std::array<std::array<float, 4>, 3> colors{{{0.5f, 0.0f, 1.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 0.5f},
            {1.0f, 1.0f, 1.0f, 1.0f}}};
        for (const bool bytes : {false, true}) {
            const std::string name = bytes ? "byte vertex colours" : "float vertex colours";
            const auto mesh = coloredTriangle(device, colors, bytes);
            LightmapBounceSurface surface;
            material.setVertexColorGamma(false);
            const bool read = makeLightmapBounceSurface(*mesh, Matrix4::identity(), &material, surface);
            check(read && surface.colors.size() == 3 && surface.positions.size() == 3 &&
                std::abs(surface.colors[0][0] - (bytes ? 128.0f / 255.0f : 0.5f)) < 1e-6f &&
                surface.colors[1][1] == 1.0f && surface.colors[0][1] == 0.0f, name + " are read, linear");
            material.setVertexColorGamma(true);
            makeLightmapBounceSurface(*mesh, Matrix4::identity(), &material, surface);
            check(surface.colors.size() == 3 &&
                std::abs(surface.colors[0][0] - gammaToLinear(bytes ? 128.0f / 255.0f : 0.5f)) < 1e-6f,
                name + " are decoded under vertexColorGamma");
        }
        material.setVertexColorGamma(false);
        material.setDiffuseVertexColor(false);
        LightmapBounceSurface surface;
        surface.colors.assign(1, {1.0f, 1.0f, 1.0f});
        check(makeLightmapBounceSurface(*coloredTriangle(device, colors, false), Matrix4::identity(), &material, surface) &&
            surface.colors.empty(), "colours routed off the diffuse leave the albedo alone");
        material.setDiffuseVertexColor(true);
        check(makeLightmapBounceSurface(*coloredTriangle(device, colors, false), Matrix4::identity(), nullptr, surface) &&
            surface.colors.empty() && surface.albedo[0] == 0.5f, "no StandardMaterial: grey, no colours");
        check(!makeLightmapBounceSurface(*coloredTriangle(device, colors, false, sizeof(PackedVertex) + 4),
            Matrix4::identity(), &material, surface), "a colour elsewhere in the vertex is not read");

        std::vector<PackedVertex> vertices;
        std::vector<uint32_t> indices;
        check(!readPackedTriangles(*coloredTriangle(device, colors, false), vertices, indices),
            "readPackedTriangles keeps to the packed layout");
    }
}

int main()
{
    testClosedBox();
    testViewFactor();
    testAlbedoMapBuilder();
    testAlbedoMaps();
    testNothingSeen();
    testDeterminism();
    testVertexColors();
    return finish("lightmap-bounce");
}

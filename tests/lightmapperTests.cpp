// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.12.2026
//
// The CPU lightmapper. Bounces against radiosity: a closed box under flat ambient gains its
// albedo's share exactly, and a floor under a ceiling that is only an occluder, lit from below,
// receives the ceiling's albedo times the analytic view factor; bounces off change nothing.
// Buried texels: a floor under a card lying on it bakes the light around the card, not black.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/math/color.h"
#include "framework/lightmapper/lightmapUnwrap.h"
#include "framework/lightmapper/lightmapper.h"
#include "framework/parsers/packedVertex.h"
#include "platform/graphics/texture.h"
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

    PackedVertex packed(const float x, const float y, const float z, const float nx, const float ny, const float nz,
        const float u1 = 0.0f, const float v1 = 0.0f)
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

    std::shared_ptr<VertexFormat> packedFormat()
    {
        return std::make_shared<VertexFormat>(56, VertexFormat::standardElements(), true, false);
    }

    /// A cube of side 2 seen from inside, unwrapped.
    std::shared_ptr<Mesh> insideCube(StubGraphicsDevice& device, const int resolution)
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
                if (side > 0) {
                    indices.insert(indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
                } else {
                    indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
                }
            }
        }
        const auto mesh = createPackedMesh(device, packedFormat(), vertices, indices, Vector3(-1.0f), Vector3(1.0f));
        LightmapUnwrapOptions options;
        options.resolution = resolution;
        options.padding = 2;
        return mesh ? unwrapLightmapMesh(device, *mesh, options) : nullptr;
    }

    /// A square of side `side` at height z facing up or down, UV1 over [0.1, 0.9].
    std::shared_ptr<Mesh> square(StubGraphicsDevice& device, const float side, const float z, const bool facingUp)
    {
        const float h = side * 0.5f;
        const float n = facingUp ? 1.0f : -1.0f;
        std::vector<PackedVertex> vertices;
        for (const auto& [x, y] : {std::pair{-h, -h}, std::pair{h, -h}, std::pair{h, h}, std::pair{-h, h}}) {
            vertices.push_back(packed(x, z, y, 0.0f, n, 0.0f, 0.1f + 0.8f * (x + h) / side, 0.1f + 0.8f * (y + h) / side));
        }
        // In x, z with y up: counter-clockwise seen from +y is 0, 3, 2, 1 here.
        const std::vector<uint32_t> indices = facingUp ? std::vector<uint32_t>{0, 3, 2, 0, 2, 1}
                                                       : std::vector<uint32_t>{0, 1, 2, 0, 2, 3};
        return createPackedMesh(device, packedFormat(), vertices, indices, Vector3(-h, z, -h), Vector3(h, z, h));
    }

    std::shared_ptr<StandardMaterial> material(const float linearAlbedo)
    {
        auto result = std::make_shared<StandardMaterial>();
        const float encoded = linearToGamma(linearAlbedo);
        result->setDiffuse(Color(encoded, encoded, encoded, 1.0f));
        result->setUseMetalness(false);
        return result;
    }

    const uint8_t* pixels(const std::shared_ptr<Texture>& texture)
    {
        return texture && texture->hasLevels() ? static_cast<const uint8_t*>(texture->getLevel(0)) : nullptr;
    }

    double cornerViewFactor(const double a, const double b, const double c)
    {
        const double x = a / c, y = b / c;
        const double sx = std::sqrt(1.0 + x * x), sy = std::sqrt(1.0 + y * y);
        return (x / sx * std::atan(y / sx) + y / sy * std::atan(x / sy)) / (2.0 * kPi);
    }

    void testClosedBox()
    {
        StubGraphicsDevice device({.cpuBuffers = true, .keepIndexData = true});
        const auto cube = insideCube(device, 64);
        if (!check(cube != nullptr, "closed box: the cube unwraps")) {
            return;
        }
        const auto grey = material(0.5f);
        Lightmapper lightmapper(&device);
        lightmapper.addOccluder(*cube, Matrix4::identity(), grey.get());
        Lightmapper::Options options;
        options.lightmapSize = 64;
        options.ambient = Color(0.4f, 0.4f, 0.4f, 1.0f);
        options.ambientOcclusion = false;
        const Lightmapper::Target target{cube.get(), Matrix4::identity(), grey.get()};

        for (const int bounces : {0, 1, 2}) {
            options.bounces = bounces;
            options.bounceSamples = 16;
            const auto textures = lightmapper.bake(std::span<const Lightmapper::Target>(&target, 1), options);
            const uint8_t* data = pixels(textures.front());
            if (!check(data != nullptr, "closed box: a lightmap with CPU pixels")) {
                return;
            }
            // 0.4 under ambient, plus 0.2 per first bounce, 0.1 more per second.
            const float expected = 0.4f * (1.0f + (bounces >= 1 ? 0.5f : 0.0f) + (bounces >= 2 ? 0.25f : 0.0f));
            const auto byte = static_cast<int>(expected * 255.0f + 0.5f);
            // Gutter texels the dilate does not reach stay black.
            int off = 0;
            int written = 0;
            for (int i = 0; i < 64 * 64; ++i) {
                if (data[i * 4] == 0) {
                    continue;
                }
                ++written;
                off += std::abs(static_cast<int>(data[i * 4]) - byte) > 1 ? 1 : 0;
            }
            check(written > 64 * 64 / 2 && off == 0, "closed box, " + std::to_string(bounces) + " bounce(s): every texel " +
                std::to_string(byte) + " (" + std::to_string(off) + " of " + std::to_string(written) + " off)");
        }
    }

    void testOccluderReflects()
    {
        StubGraphicsDevice device({.cpuBuffers = true, .keepIndexData = true});
        constexpr float kSide = 2.0f;
        constexpr float kHeight = 1.0f;
        constexpr int kSize = 32;
        const auto floor = square(device, kSide, 0.0f, true);
        const auto ceiling = square(device, kSide, kHeight, false);
        const auto white = material(0.6f);
        Lightmapper lightmapper(&device);
        // Light from below: only the ceiling's underside faces it; the floor gets bounce light alone.
        Lightmapper::Light light;
        light.direction = Vector3(0.0f, 1.0f, 0.0f);
        light.castShadows = false;
        lightmapper.addLight(light);
        lightmapper.addOccluder(*floor, Matrix4::identity(), white.get());
        lightmapper.addOccluder(*ceiling, Matrix4::identity(), white.get());
        Lightmapper::Options options;
        options.lightmapSize = kSize;
        options.ambientOcclusion = false;
        options.bounces = 1;
        options.bounceSamples = 1024;
        const Lightmapper::Target target{floor.get(), Matrix4::identity(), white.get()};
        const auto textures = lightmapper.bake(std::span<const Lightmapper::Target>(&target, 1), options);
        const uint8_t* data = pixels(textures.front());
        if (!check(data != nullptr, "occluder: a lightmap with CPU pixels")) {
            return;
        }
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
                const double h = kSide * 0.5;
                const double factor = cornerViewFactor(h - px, h - py, kHeight) + cornerViewFactor(h - px, h + py, kHeight) +
                    cornerViewFactor(h + px, h - py, kHeight) + cornerViewFactor(h + px, h + py, kHeight);
                const double expected = 0.6 * factor;
                error += std::abs(data[(static_cast<size_t>(y) * kSize + x) * 4] / 255.0 - expected) / expected;
                ++n;
            }
        }
        check(n > 300 && error / n < 0.03, "a lit occluder that is not a target reflects albedo x view factor, mean error " +
            std::to_string(100.0 * error / n) + "%");

        options.bounces = 0;
        const auto direct = lightmapper.bake(std::span<const Lightmapper::Target>(&target, 1), options);
        const uint8_t* none = pixels(direct.front());
        check(none && std::all_of(none, none + kSize * kSize * 4, [i = 0](const uint8_t value) mutable {
            return (i++ % 4 == 3) ? value == 255 : value == 0;
        }), "without bounces the floor stays dark");
    }

    void testBuriedTexels()
    {
        StubGraphicsDevice device({.cpuBuffers = true, .keepIndexData = true});
        constexpr int kSize = 64;
        const auto floor = square(device, 4.0f, 0.0f, true);
        // A one-sided card lying a hair above the middle of the floor, a quarter of its side.
        const auto card = square(device, 1.0f, 0.002f, true);
        Lightmapper lightmapper(&device);
        lightmapper.addOccluder(*floor, Matrix4::identity());
        lightmapper.addOccluder(*card, Matrix4::identity());
        Lightmapper::Options options;
        options.lightmapSize = kSize;
        options.ambient = Color(0.8f, 0.8f, 0.8f, 1.0f);
        options.aoRadius = 0.5f;
        const auto lightmap = lightmapper.bake(*floor, Matrix4::identity(), options);
        const uint8_t* data = pixels(lightmap);
        if (!check(data != nullptr, "buried: a lightmap with CPU pixels")) {
            return;
        }
        // The floor's UV1 spans [0.1, 0.9]: the card covers its middle eighth, texels 28..35.
        const auto at = [&](const int x, const int y) { return static_cast<int>(data[(y * kSize + x) * 4]); };
        int darkest = 255;
        for (int y = 26; y <= 37; ++y) {
            for (int x = 26; x <= 37; ++x) {
                darkest = std::min(darkest, at(x, y));
            }
        }
        const int open = at(12, 12);
        check(open > 190, "buried: the open floor sees the sky (" + std::to_string(open) + ")");
        // Near the card the AO dims the floor, but nothing under or around it goes black.
        check(darkest > open / 3, "buried: under and around the card the floor keeps its neighbours' light (darkest " +
            std::to_string(darkest) + " of " + std::to_string(open) + ")");
    }
}

int main()
{
    testBuriedTexels();
    testClosedBox();
    testOccluderReflects();
    return finish("lightmapper");
}

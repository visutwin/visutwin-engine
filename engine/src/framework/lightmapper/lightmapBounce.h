// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.12.2026
//
// Indirect diffuse light for baked lightmaps: each covered texel gathers, over cosine-distributed
// rays, the light the surfaces it sees reflect, read from THEIR lightmaps. A lightmap holds the
// light arriving at a surface without its albedo (the shader multiplies by it), so a hit
// contributes albedo x lightmap and the gather's mean is the indirect light in the same units.
// Each bounce gathers from the lightmaps the previous one left, so the k-th adds light that has
// been reflected k times.
//
// What the gather does not see: a ray that leaves the scene adds nothing (the sky's light is
// already in the lightmap as its ambient term); a ray that hits the BACK of a triangle, or a
// triangle of no surface given here, adds nothing either (the inside of a closed mesh is dark).
//
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <vector>

#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "framework/lightmapper/lightmapSeams.h"

namespace visutwin::canvas
{
    class Material;
    class Mesh;
    class Texture;

    /// A surface's diffuse colour over its texture coordinates: linear RGB, row 0 at v = 0,
    /// repeating in both directions, read bilinearly.
    struct LightmapAlbedoMap
    {
        int width = 0;
        int height = 0;
        std::vector<float> rgb;

        bool valid() const { return width > 0 && height > 0 && rgb.size() == static_cast<size_t>(width) * height * 3; }
    };

    /**
     * An albedo map from 8-bit RGBA pixels (sRGB-decoded when `srgb`), box-filtered in linear
     * light down to at most `maxSize` texels a side: the gather's rays land at random points, so
     * a coarse level is all it can use, and it keeps a surface's colours without its texture's noise.
     */
    LightmapAlbedoMap makeLightmapAlbedoMap(int width, int height, std::span<const uint8_t> rgba, bool srgb,
        int maxSize = 256);

    /// One lightmapped surface, in world space.
    struct LightmapBounceSurface
    {
        std::vector<Vector3> positions;
        /// Per vertex, not necessarily unit length.
        std::vector<Vector3> normals;
        std::vector<std::array<float, 2>> uv1;
        /// Triangles over the vertices, counter-clockwise seen from the front.
        std::vector<uint32_t> indices;
        /// Linear diffuse reflectance: the material's diffuse colour less its metalness; the
        /// albedo map, where there is one, multiplies it.
        std::array<float, 3> albedo{0.5f, 0.5f, 0.5f};
        std::shared_ptr<const LightmapAlbedoMap> albedoMap;
        /// Per vertex, the albedo map's coordinates with any texture transform applied.
        std::vector<std::array<float, 2>> albedoUv;
        /// Per vertex, linear colours multiplying the albedo; empty for none.
        std::vector<std::array<float, 3>> colors;
        /// The baked light; the indirect light is added to its covered texels.
        LightmapImage* lightmap = nullptr;
        /// For a surface with no lightmap: the light arriving at a world point with the given unit
        /// normal, evaluated at each hit, from several threads at once. A surface with neither only
        /// blocks. Its light is direct only: no bounce reaches it.
        std::function<std::array<float, 3>(const Vector3& position, const Vector3& normal)> incident;
    };

    /// One albedo map per texture, shared by the surfaces that use it.
    using LightmapAlbedoMapCache = std::map<const Texture*, std::shared_ptr<const LightmapAlbedoMap>>;

    /**
     * A bounce surface from a mesh in the packed layout (triangle list, CPU storage) at a world
     * transform, without its lightmap: albedo from a StandardMaterial's diffuse colour less its
     * metalness (0.5 grey for any other material or none), its 8-bit diffuse map, from the
     * texture's CPU pixels or read back, at the base colour's UV set and transform, and its vertex
     * colours where the material routes them to the diffuse. False when the mesh cannot be read.
     */
    bool makeLightmapBounceSurface(const Mesh& mesh, const Matrix4& worldTransform, const Material* material,
        LightmapBounceSurface& surface, LightmapAlbedoMapCache* cache = nullptr);

    struct LightmapBounceOptions
    {
        int bounces = 1;
        /// Rays per texel and bounce.
        int samples = 64;
        /// Half-width in texels of the smoothing of the gathered light, which only mixes texels
        /// that face the same way and lie near each other in space; 0 keeps the raw gather.
        int filterRadius = 2;
        /// Worker threads; 0 takes the hardware's count.
        unsigned threads = 0;
    };

    struct LightmapBounceStats
    {
        size_t texels = 0;   // gathering texels, over all surfaces
        size_t rays = 0;     // over all bounces
    };

    /**
     * Adds `options.bounces` bounces of indirect light to the surfaces' lightmaps. Every surface is
     * also an occluder. Texels are gathered where a texel centre falls inside a triangle in UV1 and
     * the lightmap marks it covered; the result for the same input is the same on every run.
     */
    LightmapBounceStats addLightmapBounces(std::span<LightmapBounceSurface> surfaces,
        const LightmapBounceOptions& options = {});
}

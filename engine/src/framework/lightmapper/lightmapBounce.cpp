// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.12.2026
//
#include "lightmapBounce.h"

#include <algorithm>
#include <cmath>
#include <thread>

#include "core/math/color.h"
#include "framework/lightmapper/lightmapUnwrap.h"
#include "framework/lightmapper/lightmapperBvh.h"
#include "framework/parsers/packedVertex.h"
#include "platform/graphics/texture.h"
#include "scene/materials/standardMaterial.h"

namespace visutwin::canvas
{
    namespace
    {
        constexpr float kPi = 3.14159265358979f;

        // A texel that gathers: where its centre lies on the surface.
        struct GatherTexel
        {
            uint32_t pixel = 0;
            Vector3 position;
            Vector3 normal;          // shading, unit
            Vector3 faceNormal;      // geometric, unit
            float size = 0.0f;       // world length of a texel here
        };

        // Where a BVH triangle came from.
        struct TriangleSource
        {
            uint32_t surface = 0;
            uint32_t first = 0;      // index of its first corner in the surface's indices
            Vector3 faceNormal;
        };

        float radicalInverse(uint32_t bits)
        {
            bits = (bits << 16u) | (bits >> 16u);
            bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
            bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
            bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
            bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
            return static_cast<float>(bits) * 2.3283064365386963e-10f;
        }

        uint32_t hash(uint32_t x)
        {
            x ^= x >> 16u;
            x *= 0x7feb352du;
            x ^= x >> 15u;
            x *= 0x846ca68bu;
            x ^= x >> 16u;
            return x;
        }

        float unitFloat(const uint32_t bits) { return static_cast<float>(bits >> 8u) * (1.0f / 16777216.0f); }

        // An orthonormal frame around a unit normal (Duff et al. 2017).
        void basis(const Vector3& n, Vector3& t, Vector3& b)
        {
            const float sign = std::copysign(1.0f, n.getZ());
            const float a = -1.0f / (sign + n.getZ());
            const float c = n.getX() * n.getY() * a;
            t = Vector3(1.0f + sign * n.getX() * n.getX() * a, sign * c, -sign * n.getX());
            b = Vector3(c, sign + n.getY() * n.getY() * a, -n.getY());
        }

        Vector3 unitOr(const Vector3& v, const Vector3& fallback)
        {
            const float length = v.length();
            return length > 1e-20f ? v * (1.0f / length) : fallback;
        }

        // Bilinear, texel centres at half-integers, clamped at the border.
        std::array<float, 3> sampleBilinear(const LightmapImage& image, const float u, const float v)
        {
            const float fx = u * static_cast<float>(image.width) - 0.5f;
            const float fy = v * static_cast<float>(image.height) - 0.5f;
            const float x0 = std::floor(fx);
            const float y0 = std::floor(fy);
            const float tx = fx - x0;
            const float ty = fy - y0;
            const auto clampX = [&](const float x) { return std::clamp(static_cast<int>(x), 0, image.width - 1); };
            const auto clampY = [&](const float y) { return std::clamp(static_cast<int>(y), 0, image.height - 1); };
            const int xa = clampX(x0), xb = clampX(x0 + 1.0f);
            const int ya = clampY(y0), yb = clampY(y0 + 1.0f);
            const float* p00 = &image.rgba[(static_cast<size_t>(ya) * image.width + xa) * 4];
            const float* p10 = &image.rgba[(static_cast<size_t>(ya) * image.width + xb) * 4];
            const float* p01 = &image.rgba[(static_cast<size_t>(yb) * image.width + xa) * 4];
            const float* p11 = &image.rgba[(static_cast<size_t>(yb) * image.width + xb) * 4];
            std::array<float, 3> out{};
            for (size_t c = 0; c < 3; ++c) {
                out[c] = (p00[c] * (1.0f - tx) + p10[c] * tx) * (1.0f - ty) + (p01[c] * (1.0f - tx) + p11[c] * tx) * ty;
            }
            return out;
        }

        std::array<float, 3> sampleAlbedo(const LightmapAlbedoMap& map, const float u, const float v)
        {
            const float fx = u * static_cast<float>(map.width) - 0.5f;
            const float fy = v * static_cast<float>(map.height) - 0.5f;
            const float x0 = std::floor(fx);
            const float y0 = std::floor(fy);
            const float tx = fx - x0;
            const float ty = fy - y0;
            const auto wrap = [](const float value, const int size) {
                const auto i = static_cast<long long>(value) % size;
                return static_cast<size_t>(i < 0 ? i + size : i);
            };
            const size_t xa = wrap(x0, map.width), xb = wrap(x0 + 1.0f, map.width);
            const size_t ya = wrap(y0, map.height), yb = wrap(y0 + 1.0f, map.height);
            const auto at = [&](const size_t x, const size_t y) { return &map.rgb[(y * map.width + x) * 3]; };
            const float* p00 = at(xa, ya);
            const float* p10 = at(xb, ya);
            const float* p01 = at(xa, yb);
            const float* p11 = at(xb, yb);
            std::array<float, 3> out{};
            for (size_t c = 0; c < 3; ++c) {
                out[c] = (p00[c] * (1.0f - tx) + p10[c] * tx) * (1.0f - ty) + (p01[c] * (1.0f - tx) + p11[c] * tx) * ty;
            }
            return out;
        }

        // Texel centres inside each triangle in UV1, the first triangle winning where charts overlap.
        std::vector<GatherTexel> rasterize(const LightmapBounceSurface& surface)
        {
            const LightmapImage& image = *surface.lightmap;
            const int width = image.width;
            const int height = image.height;
            std::vector<uint8_t> taken(static_cast<size_t>(width) * height, 0);
            std::vector<GatherTexel> texels;
            for (size_t f = 0; f + 2 < surface.indices.size(); f += 3) {
                const uint32_t i0 = surface.indices[f], i1 = surface.indices[f + 1], i2 = surface.indices[f + 2];
                if (i0 >= surface.positions.size() || i1 >= surface.positions.size() || i2 >= surface.positions.size()) {
                    continue;
                }
                const float ax = surface.uv1[i0][0] * width, ay = surface.uv1[i0][1] * height;
                const float bx = surface.uv1[i1][0] * width, by = surface.uv1[i1][1] * height;
                const float cx = surface.uv1[i2][0] * width, cy = surface.uv1[i2][1] * height;
                const float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
                if (!(std::abs(area) > 1e-12f)) {
                    continue;
                }
                const Vector3& p0 = surface.positions[i0];
                const Vector3& p1 = surface.positions[i1];
                const Vector3& p2 = surface.positions[i2];
                const Vector3 cross = (p1 - p0).cross(p2 - p0);
                const float worldArea = cross.length() * 0.5f;
                if (!(worldArea > 0.0f)) {
                    continue;
                }
                const Vector3 faceNormal = cross * (1.0f / (2.0f * worldArea));
                const float size = std::sqrt(worldArea / (std::abs(area) * 0.5f));
                const int x0 = std::max(0, static_cast<int>(std::floor(std::min({ax, bx, cx}) - 0.5f)));
                const int x1 = std::min(width - 1, static_cast<int>(std::ceil(std::max({ax, bx, cx}) - 0.5f)));
                const int y0 = std::max(0, static_cast<int>(std::floor(std::min({ay, by, cy}) - 0.5f)));
                const int y1 = std::min(height - 1, static_cast<int>(std::ceil(std::max({ay, by, cy}) - 0.5f)));
                for (int y = y0; y <= y1; ++y) {
                    for (int x = x0; x <= x1; ++x) {
                        const size_t pixel = static_cast<size_t>(y) * width + x;
                        if (taken[pixel] || !(image.rgba[pixel * 4 + 3] > 0.0f)) {
                            continue;
                        }
                        const float px = x + 0.5f, py = y + 0.5f;
                        float w0 = ((bx - px) * (cy - py) - (by - py) * (cx - px)) / area;
                        float w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) {
                            continue;
                        }
                        // A centre on the triangle's edge (a chart's border passes through texel
                        // centres) is drawn just inside, so that its rays cannot start on the
                        // neighbouring wall of a corner and leave through it.
                        constexpr float kInset = 1e-3f;
                        w0 = std::max(w0, kInset);
                        w1 = std::max(w1, kInset);
                        w2 = std::max(w2, kInset);
                        const float total = w0 + w1 + w2;
                        w0 /= total;
                        w1 /= total;
                        w2 /= total;
                        taken[pixel] = 1;
                        GatherTexel texel;
                        texel.pixel = static_cast<uint32_t>(pixel);
                        texel.position = p0 * w0 + p1 * w1 + p2 * w2;
                        const Vector3 shading = surface.normals[i0] * w0 + surface.normals[i1] * w1 + surface.normals[i2] * w2;
                        texel.faceNormal = faceNormal;
                        // A shading normal turned past the face would gather from behind it.
                        texel.normal = unitOr(shading, faceNormal);
                        if (texel.normal.dot(faceNormal) <= 0.0f) {
                            texel.normal = faceNormal;
                        }
                        texel.size = size;
                        texels.push_back(texel);
                    }
                }
            }
            return texels;
        }

        template <typename Body>
        void parallelFor(const size_t count, const unsigned threads, const Body& body)
        {
            const size_t workers = std::clamp<size_t>(threads, 1, std::max<size_t>(1, count / 256));
            if (workers <= 1) {
                body(0, count);
                return;
            }
            std::vector<std::thread> pool;
            pool.reserve(workers);
            for (size_t w = 0; w < workers; ++w) {
                pool.emplace_back([&, w] { body(count * w / workers, count * (w + 1) / workers); });
            }
            for (std::thread& thread : pool) {
                thread.join();
            }
        }
    }

    LightmapAlbedoMap makeLightmapAlbedoMap(const int width, const int height, const std::span<const uint8_t> rgba,
        const bool srgb, const int maxSize)
    {
        LightmapAlbedoMap map;
        if (width <= 0 || height <= 0 || rgba.size() < static_cast<size_t>(width) * height * 4) {
            return map;
        }
        std::array<float, 256> decode{};
        for (size_t i = 0; i < decode.size(); ++i) {
            const float value = static_cast<float>(i) / 255.0f;
            decode[i] = srgb ? (value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f)) : value;
        }
        const int limit = std::max(1, maxSize);
        const int stepX = (width + limit - 1) / limit;
        const int stepY = (height + limit - 1) / limit;
        map.width = (width + stepX - 1) / stepX;
        map.height = (height + stepY - 1) / stepY;
        map.rgb.assign(static_cast<size_t>(map.width) * map.height * 3, 0.0f);
        for (int y = 0; y < map.height; ++y) {
            for (int x = 0; x < map.width; ++x) {
                std::array<double, 3> sum{};
                int count = 0;
                for (int sy = y * stepY; sy < std::min(height, (y + 1) * stepY); ++sy) {
                    for (int sx = x * stepX; sx < std::min(width, (x + 1) * stepX); ++sx) {
                        const uint8_t* px = &rgba[(static_cast<size_t>(sy) * width + sx) * 4];
                        for (size_t c = 0; c < 3; ++c) {
                            sum[c] += decode[px[c]];
                        }
                        ++count;
                    }
                }
                for (size_t c = 0; c < 3; ++c) {
                    map.rgb[(static_cast<size_t>(y) * map.width + x) * 3 + c] = static_cast<float>(sum[c] / count);
                }
            }
        }
        return map;
    }

    namespace
    {
        std::shared_ptr<const LightmapAlbedoMap> albedoMapOf(Texture* map)
        {
            if (!map || map->format() != PixelFormat::PIXELFORMAT_RGBA8) {
                return nullptr;
            }
            const int width = static_cast<int>(map->width());
            const int height = static_cast<int>(map->height());
            const size_t size = static_cast<size_t>(width) * height * 4;
            std::vector<uint8_t> bytes;
            if (map->hasLevels() && map->getLevel(0) && map->getLevelDataSize(0) >= size) {
                const auto* pixels = static_cast<const uint8_t*>(map->getLevel(0));
                bytes.assign(pixels, pixels + size);
            } else if (!map->read(bytes) || bytes.size() < size) {
                return nullptr;
            }
            auto albedo = std::make_shared<LightmapAlbedoMap>(makeLightmapAlbedoMap(width, height, bytes, map->srgb()));
            return albedo->valid() ? albedo : nullptr;
        }
    }

    bool makeLightmapBounceSurface(const Mesh& mesh, const Matrix4& world, const Material* material,
        LightmapBounceSurface& surface, LightmapAlbedoMapCache* cache)
    {
        std::vector<PackedVertex> vertices;
        std::vector<uint32_t> indices;
        std::vector<std::array<float, 4>> colors;
        if (!readPackedTrianglesAndColors(mesh, vertices, indices, colors)) {
            return false;
        }
        const Matrix4 normalMatrix = world.inverse().transpose();
        surface.positions.clear();
        surface.normals.clear();
        surface.uv1.clear();
        surface.albedoUv.clear();
        surface.albedoMap.reset();
        surface.colors.clear();
        surface.positions.reserve(vertices.size());
        surface.normals.reserve(vertices.size());
        surface.uv1.reserve(vertices.size());
        for (const PackedVertex& v : vertices) {
            surface.positions.push_back(world.transformPoint(Vector3(v.px, v.py, v.pz)));
            surface.normals.push_back(Vector3(v.nx, v.ny, v.nz).transformNormal(normalMatrix));
            surface.uv1.push_back({v.u1, v.v1});
        }
        // A mirroring transform turns the winding over.
        const Vector3 origin = world.transformPoint(Vector3(0.0f, 0.0f, 0.0f));
        const Vector3 x = world.transformPoint(Vector3(1.0f, 0.0f, 0.0f)) - origin;
        const Vector3 y = world.transformPoint(Vector3(0.0f, 1.0f, 0.0f)) - origin;
        const Vector3 z = world.transformPoint(Vector3(0.0f, 0.0f, 1.0f)) - origin;
        if (x.cross(y).dot(z) < 0.0f) {
            for (size_t f = 0; f + 2 < indices.size(); f += 3) {
                std::swap(indices[f + 1], indices[f + 2]);
            }
        }
        surface.indices = std::move(indices);

        const auto* standard = dynamic_cast<const StandardMaterial*>(material);
        if (!standard) {
            surface.albedo = {0.5f, 0.5f, 0.5f};
            return true;
        }
        const Color& colour = standard->diffuse();
        surface.albedo = {gammaToLinear(colour.r), gammaToLinear(colour.g), gammaToLinear(colour.b)};
        const float dielectric = standard->useMetalness() ? 1.0f - std::clamp(standard->metalness(), 0.0f, 1.0f) : 1.0f;
        for (float& channel : surface.albedo) {
            channel = std::clamp(channel * dielectric, 0.0f, 1.0f);
        }
        // The forward shader's vertex tint: linear unless the material says gamma.
        if (standard->diffuseVertexColor() && !colors.empty()) {
            const bool gamma = standard->vertexColorGamma();
            surface.colors.reserve(colors.size());
            for (const auto& c : colors) {
                std::array<float, 3> linear{};
                for (size_t k = 0; k < 3; ++k) {
                    const float value = std::clamp(c[k], 0.0f, 1.0f);
                    linear[k] = gamma ? gammaToLinear(value) : value;
                }
                surface.colors.push_back(linear);
            }
        }
        Texture* map = standard->diffuseMap();
        if (!map) {
            return true;
        }
        std::shared_ptr<const LightmapAlbedoMap> albedoMap;
        if (cache) {
            auto cached = cache->find(map);
            if (cached == cache->end()) {
                cached = cache->emplace(map, albedoMapOf(map)).first;
            }
            albedoMap = cached->second;
        } else {
            albedoMap = albedoMapOf(map);
        }
        if (!albedoMap) {
            return true;
        }
        // The shader's UV set and transform for the base colour.
        float row0[4], row1[4];
        Material::packTextureTransform({standard->diffuseMapTiling(), standard->diffuseMapOffset(),
            standard->diffuseMapRotation()}, row0, row1);
        const bool uv1 = standard->baseColorUvSet() == 1;
        surface.albedoMap = std::move(albedoMap);
        surface.albedoUv.reserve(vertices.size());
        for (const PackedVertex& v : vertices) {
            const float u = uv1 ? v.u1 : v.u;
            const float w = uv1 ? v.v1 : v.v;
            surface.albedoUv.push_back({row0[0] * u + row0[1] * w + row0[2], row1[0] * u + row1[1] * w + row1[2]});
        }
        return true;
    }

    LightmapBounceStats addLightmapBounces(const std::span<LightmapBounceSurface> surfaces,
        const LightmapBounceOptions& options)
    {
        LightmapBounceStats stats;
        if (options.bounces <= 0 || options.samples <= 0) {
            return stats;
        }

        std::vector<BvhTriangle> triangles;
        std::vector<TriangleSource> sources;
        std::vector<std::vector<GatherTexel>> gather(surfaces.size());
        Vector3 lo(1e30f), hi(-1e30f);
        for (size_t s = 0; s < surfaces.size(); ++s) {
            const LightmapBounceSurface& surface = surfaces[s];
            const bool hasLightmap = surface.lightmap && surface.lightmap->valid();
            const bool usable = surface.normals.size() == surface.positions.size() &&
                (!hasLightmap || surface.uv1.size() == surface.positions.size());
            for (size_t f = 0; usable && f + 2 < surface.indices.size(); f += 3) {
                const uint32_t i0 = surface.indices[f], i1 = surface.indices[f + 1], i2 = surface.indices[f + 2];
                if (i0 >= surface.positions.size() || i1 >= surface.positions.size() || i2 >= surface.positions.size()) {
                    continue;
                }
                const BvhTriangle tri{surface.positions[i0], surface.positions[i1], surface.positions[i2]};
                triangles.push_back(tri);
                sources.push_back({static_cast<uint32_t>(s), static_cast<uint32_t>(f),
                    unitOr((tri.b - tri.a).cross(tri.c - tri.a), Vector3(0.0f, 0.0f, 0.0f))});
                for (const Vector3& p : {tri.a, tri.b, tri.c}) {
                    lo = Vector3::min(lo, p);
                    hi = Vector3::max(hi, p);
                }
            }
            if (usable && hasLightmap) {
                gather[s] = rasterize(surface);
                stats.texels += gather[s].size();
            }
        }
        if (triangles.empty() || stats.texels == 0) {
            return stats;
        }
        std::vector<uint8_t> mapped(surfaces.size(), 0);
        std::vector<uint8_t> colored(surfaces.size(), 0);
        for (size_t s = 0; s < surfaces.size(); ++s) {
            mapped[s] = surfaces[s].albedoMap && surfaces[s].albedoMap->valid() &&
                surfaces[s].albedoUv.size() == surfaces[s].positions.size();
            colored[s] = surfaces[s].colors.size() == surfaces[s].positions.size();
        }
        LightmapperBvh bvh;
        bvh.build(triangles);
        // Off the surface by a little more than float rounding at the scene's scale.
        const float offset = std::max(1.0f, Vector3::max(lo.abs(), hi.abs()).maxComponent()) * 2e-5f;
        const unsigned threads = options.threads > 0 ? options.threads : std::max(1u, std::thread::hardware_concurrency());

        // The light leaving each surface is read from `source`: its lightmap plus what earlier
        // bounces added at the gathering texels, every other texel filled from them, so that a hit
        // near a chart's edge reads neither black nor a texel the bounces never reached.
        std::vector<LightmapImage> source(surfaces.size());
        std::vector<std::vector<std::array<float, 3>>> indirect(surfaces.size());
        for (size_t s = 0; s < surfaces.size(); ++s) {
            indirect[s].assign(gather[s].size(), {0.0f, 0.0f, 0.0f});
        }

        for (int bounce = 0; bounce < options.bounces; ++bounce) {
            for (size_t s = 0; s < surfaces.size(); ++s) {
                if (!surfaces[s].lightmap || !surfaces[s].lightmap->valid()) {
                    continue;
                }
                source[s] = *surfaces[s].lightmap;
                for (size_t i = 3; i < source[s].rgba.size(); i += 4) {
                    source[s].rgba[i] = 0.0f;
                }
                for (size_t t = 0; t < gather[s].size(); ++t) {
                    float* px = &source[s].rgba[static_cast<size_t>(gather[s][t].pixel) * 4];
                    for (size_t c = 0; c < 3; ++c) {
                        px[c] += indirect[s][t][c];
                    }
                    px[3] = 1.0f;
                }
                fillLightmapGutters(source[s]);
            }

            for (size_t s = 0; s < surfaces.size(); ++s) {
                std::vector<GatherTexel>& texels = gather[s];
                if (texels.empty()) {
                    continue;
                }
                std::vector<std::array<float, 3>> next(texels.size());
                const auto seedOf = static_cast<uint32_t>(s * 0x9e3779b9u + static_cast<uint32_t>(bounce) * 0x85ebca6bu);
                parallelFor(texels.size(), threads, [&](const size_t begin, const size_t end) {
                    for (size_t t = begin; t < end; ++t) {
                        const GatherTexel& texel = texels[t];
                        Vector3 tangent, bitangent;
                        basis(texel.normal, tangent, bitangent);
                        const Vector3 origin = texel.position + texel.faceNormal * offset;
                        // One random shift of a Hammersley set per texel: low discrepancy, no shared pattern.
                        const uint32_t h = hash(texel.pixel ^ seedOf);
                        const float shiftU = unitFloat(h);
                        const float shiftV = unitFloat(hash(h));
                        std::array<double, 3> sum{};
                        for (int i = 0; i < options.samples; ++i) {
                            float u = static_cast<float>(i) / static_cast<float>(options.samples) + shiftU;
                            float v = radicalInverse(static_cast<uint32_t>(i)) + shiftV;
                            u -= std::floor(u);
                            v -= std::floor(v);
                            const float r = std::sqrt(u);
                            const float phi = 2.0f * kPi * v;
                            const Vector3 direction = tangent * (r * std::cos(phi)) + bitangent * (r * std::sin(phi)) +
                                texel.normal * std::sqrt(std::max(0.0f, 1.0f - u));
                            if (direction.dot(texel.faceNormal) <= 0.0f) {
                                continue;
                            }
                            BvhHit hit;
                            if (!bvh.closestHit(origin, direction, 1e30f, hit, 0.0f)) {
                                continue;
                            }
                            const TriangleSource& from = sources[hit.triangle];
                            if (direction.dot(from.faceNormal) >= 0.0f) {
                                continue;   // the back of a triangle
                            }
                            const LightmapBounceSurface& other = surfaces[from.surface];
                            const float w = 1.0f - hit.u - hit.v;
                            const uint32_t i0 = other.indices[from.first];
                            const uint32_t i1 = other.indices[from.first + 1];
                            const uint32_t i2 = other.indices[from.first + 2];
                            std::array<float, 3> light{};
                            if (other.lightmap && other.lightmap->valid()) {
                                const auto& a = other.uv1[i0];
                                const auto& b = other.uv1[i1];
                                const auto& c = other.uv1[i2];
                                light = sampleBilinear(source[from.surface], a[0] * w + b[0] * hit.u + c[0] * hit.v,
                                    a[1] * w + b[1] * hit.u + c[1] * hit.v);
                            } else if (other.incident) {
                                const Vector3 point = other.positions[i0] * w + other.positions[i1] * hit.u +
                                    other.positions[i2] * hit.v;
                                Vector3 normal = unitOr(other.normals[i0] * w + other.normals[i1] * hit.u +
                                    other.normals[i2] * hit.v, from.faceNormal);
                                if (normal.dot(from.faceNormal) <= 0.0f) {
                                    normal = from.faceNormal;
                                }
                                light = other.incident(point, normal);
                            } else {
                                continue;
                            }
                            std::array<float, 3> albedo = other.albedo;
                            if (mapped[from.surface]) {
                                const auto& ma = other.albedoUv[i0];
                                const auto& mb = other.albedoUv[i1];
                                const auto& mc = other.albedoUv[i2];
                                const auto texel = sampleAlbedo(*other.albedoMap, ma[0] * w + mb[0] * hit.u + mc[0] * hit.v,
                                    ma[1] * w + mb[1] * hit.u + mc[1] * hit.v);
                                for (size_t k = 0; k < 3; ++k) {
                                    albedo[k] *= texel[k];
                                }
                            }
                            if (colored[from.surface]) {
                                const auto& ca = other.colors[i0];
                                const auto& cb = other.colors[i1];
                                const auto& cc = other.colors[i2];
                                for (size_t k = 0; k < 3; ++k) {
                                    albedo[k] *= ca[k] * w + cb[k] * hit.u + cc[k] * hit.v;
                                }
                            }
                            for (size_t k = 0; k < 3; ++k) {
                                sum[k] += static_cast<double>(albedo[k]) * light[k];
                            }
                        }
                        for (size_t k = 0; k < 3; ++k) {
                            next[t][k] = static_cast<float>(sum[k] / options.samples);
                        }
                    }
                });
                stats.rays += texels.size() * static_cast<size_t>(options.samples);

                if (options.filterRadius > 0) {
                    const int width = surfaces[s].lightmap->width;
                    const int height = surfaces[s].lightmap->height;
                    std::vector<int32_t> texelAt(static_cast<size_t>(width) * height, -1);
                    for (size_t t = 0; t < texels.size(); ++t) {
                        texelAt[texels[t].pixel] = static_cast<int32_t>(t);
                    }
                    const int radius = options.filterRadius;
                    std::vector<std::array<float, 3>> smoothed(texels.size());
                    parallelFor(texels.size(), threads, [&](const size_t begin, const size_t end) {
                        for (size_t t = begin; t < end; ++t) {
                            const GatherTexel& centre = texels[t];
                            const int cx = static_cast<int>(centre.pixel % static_cast<uint32_t>(width));
                            const int cy = static_cast<int>(centre.pixel / static_cast<uint32_t>(width));
                            // Neighbours in the atlas that are also neighbours on the surface.
                            const float reach = (static_cast<float>(radius) + 1.0f) * 1.5f * centre.size;
                            std::array<double, 3> sum{};
                            int n = 0;
                            for (int y = std::max(0, cy - radius); y <= std::min(height - 1, cy + radius); ++y) {
                                for (int x = std::max(0, cx - radius); x <= std::min(width - 1, cx + radius); ++x) {
                                    const int32_t other = texelAt[static_cast<size_t>(y) * width + x];
                                    if (other < 0) {
                                        continue;
                                    }
                                    const GatherTexel& o = texels[static_cast<size_t>(other)];
                                    if (o.normal.dot(centre.normal) < 0.9f || (o.position - centre.position).length() > reach) {
                                        continue;
                                    }
                                    for (size_t k = 0; k < 3; ++k) {
                                        sum[k] += next[static_cast<size_t>(other)][k];
                                    }
                                    ++n;
                                }
                            }
                            for (size_t k = 0; k < 3; ++k) {
                                smoothed[t][k] = static_cast<float>(sum[k] / std::max(n, 1));
                            }
                        }
                    });
                    next = std::move(smoothed);
                }
                // Applied after every surface gathered, so a bounce reads only the previous one.
                indirect[s] = std::move(next);
            }
        }

        // Covered texels whose centre no triangle claimed take the nearest gathered light.
        for (size_t s = 0; s < surfaces.size(); ++s) {
            LightmapImage* lightmap = surfaces[s].lightmap;
            if (!lightmap || !lightmap->valid() || gather[s].empty()) {
                continue;
            }
            LightmapImage added;
            added.width = lightmap->width;
            added.height = lightmap->height;
            added.rgba.assign(lightmap->rgba.size(), 0.0f);
            for (size_t t = 0; t < gather[s].size(); ++t) {
                float* px = &added.rgba[static_cast<size_t>(gather[s][t].pixel) * 4];
                px[0] = indirect[s][t][0];
                px[1] = indirect[s][t][1];
                px[2] = indirect[s][t][2];
                px[3] = 1.0f;
            }
            fillLightmapGutters(added);
            for (size_t i = 0; i < lightmap->rgba.size(); i += 4) {
                if (lightmap->rgba[i + 3] > 0.0f) {
                    for (size_t c = 0; c < 3; ++c) {
                        lightmap->rgba[i + c] += added.rgba[i + c];
                    }
                }
            }
        }
        return stats;
    }
}

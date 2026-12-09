// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2025
//
#include "lightmapper.h"
#include "lightmapperBvh.h"
#include "lightmapBounce.h"
#include "lightmapSeams.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <span>
#include <thread>

#include <spdlog/spdlog.h>

#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/texture.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/mesh.h"

namespace visutwin::canvas
{
    namespace
    {
        // The parsers' 56-byte layout; larger strides (skinned 88) share it as a prefix.
        constexpr size_t OFF_POS = 0;    // float3
        constexpr size_t OFF_NRM = 12;   // float3
        constexpr size_t OFF_UV1 = 48;   // float2

        struct Vertex { Vector3 pos; Vector3 nrm; float u1; float v1; };

        float readF(const uint8_t* base, const size_t off)
        {
            float v;
            std::memcpy(&v, base + off, sizeof(float));
            return v;
        }

        template <typename Emit>
        void forEachTriangle(const Mesh& mesh, const Emit& emit)
        {
            const auto vb = mesh.getVertexBuffer();
            const auto ib = mesh.getIndexBuffer(0);
            if (!vb || vb->storage().empty() || !vb->format()) {
                return;
            }
            const size_t stride = static_cast<size_t>(vb->format()->size());
            const uint8_t* vdata = vb->storage().data();
            const int numVerts = vb->numVertices();

            const auto vtx = [&](const uint32_t i) -> Vertex {
                const uint8_t* p = vdata + static_cast<size_t>(i) * stride;
                return {Vector3(readF(p, OFF_POS), readF(p, OFF_POS + 4), readF(p, OFF_POS + 8)),
                        Vector3(readF(p, OFF_NRM), readF(p, OFF_NRM + 4), readF(p, OFF_NRM + 8)),
                        readF(p, OFF_UV1), readF(p, OFF_UV1 + 4)};
            };

            if (ib && !ib->storage().empty()) {
                const uint8_t* idx = ib->storage().data();
                const size_t elem = (ib->format() == INDEXFORMAT_UINT32) ? 4
                                   : (ib->format() == INDEXFORMAT_UINT16) ? 2 : 1;
                const size_t idxCount = ib->storage().size() / elem;
                const auto index = [&](const size_t k) -> uint32_t {
                    switch (ib->format()) {
                        case INDEXFORMAT_UINT32: { uint32_t v; std::memcpy(&v, idx + k * 4, 4); return v; }
                        case INDEXFORMAT_UINT16: { uint16_t v; std::memcpy(&v, idx + k * 2, 2); return v; }
                        default: return idx[k];
                    }
                };
                for (size_t k = 0; k + 2 < idxCount; k += 3) {
                    emit(vtx(index(k)), vtx(index(k + 1)), vtx(index(k + 2)));
                }
            } else {
                for (int k = 0; k + 2 < numVerts; k += 3) {
                    emit(vtx(static_cast<uint32_t>(k)), vtx(static_cast<uint32_t>(k + 1)),
                         vtx(static_cast<uint32_t>(k + 2)));
                }
            }
        }

        // van der Corput radical inverse (base 2) for low-discrepancy AO.
        float radicalInverse2(uint32_t bits)
        {
            bits = (bits << 16u) | (bits >> 16u);
            bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
            bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
            bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
            bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
            return static_cast<float>(bits) * 2.3283064365386963e-10f;
        }

        /// Lightmaps store LINEAR light, sampled without a decode.
        uint8_t toLightmapByte(const float linear)
        {
            const float c = std::clamp(linear, 0.0f, 1.0f);
            return static_cast<uint8_t>(c * 255.0f + 0.5f);
        }

        constexpr float GOLDEN_ANGLE = 2.399963229728653f;

        /// Evenly spread points in a unit disc.
        void circlePointDeterministic(float& x, float& y, const int index, const int numPoints)
        {
            const float theta = static_cast<float>(index) * GOLDEN_ANGLE;
            const float r = std::sqrt(static_cast<float>(index) / static_cast<float>(std::max(numPoints, 1)));
            x = r * std::cos(theta);
            y = r * std::sin(theta);
        }

        /// Fibonacci sphere, optionally only its top `end` part (y from +1 down).
        Vector3 spherePointDeterministic(const int index, const int numPoints, const float end)
        {
            const float start = 1.0f;                 // 1 - 2 * 0
            const float finish = 1.0f - 2.0f * end;
            const float t = static_cast<float>(index) / static_cast<float>(std::max(numPoints, 1));
            const float y = start + (finish - start) * t;
            const float radius = std::sqrt(std::max(0.0f, 1.0f - y * y));
            const float theta = GOLDEN_ANGLE * static_cast<float>(index);
            return Vector3(std::cos(theta) * radius, y, std::sin(theta) * radius);
        }

        int nextPowerOfTwo(int value)
        {
            int result = 1;
            while (result < value) {
                result <<= 1;
            }
            return result;
        }

    }

    Lightmapper::Lightmapper(GraphicsDevice* device) : _device(device) {}

    void Lightmapper::clear()
    {
        _lights.clear();
        _occluders.clear();
        _occluderMeshes.clear();
    }

    void Lightmapper::addOccluder(const Mesh& mesh, const Matrix4& worldTransform, const Material* material)
    {
        _occluderMeshes.push_back({&mesh, worldTransform, material});
        forEachTriangle(mesh, [&](const Vertex& v0, const Vertex& v1, const Vertex& v2) {
            _occluders.push_back({worldTransform.transformPoint(v0.pos),
                                  worldTransform.transformPoint(v1.pos),
                                  worldTransform.transformPoint(v2.pos)});
        });
    }

    namespace
    {
        // Fixed, or from the world bounds capped at the device's texture limit.
        int resolveLightmapSize(const Mesh& target, const Matrix4& worldTransform,
            const Lightmapper::Options& options, const int maxSize)
        {
            const int size = std::clamp(options.lightmapSize, 8, maxSize);
            if (options.sizeMultiplier <= 0.0f) {
                return size;
            }
            Vector3 bmin(1e30f, 1e30f, 1e30f);
            Vector3 bmax(-1e30f, -1e30f, -1e30f);
            forEachTriangle(target, [&](const Vertex& a, const Vertex& b, const Vertex& c) {
                for (const auto& v : {a, b, c}) {
                    const Vector3 w = worldTransform.transformPoint(v.pos);
                    bmin = Vector3::min(bmin, w);
                    bmax = Vector3::max(bmax, w);
                }
            });
            if (bmax.getX() < bmin.getX()) {
                return size;   // no triangles
            }
            // the half extents and the three face areas, unit area per axis
            const Vector3 half = (bmax - bmin) * 0.5f;
            const float hx = half.getX();
            const float hy = half.getY();
            const float hz = half.getZ();
            const float totalArea = std::sqrt(hy * hz + hx * hz + hx * hy);
            return std::clamp(nextPowerOfTwo(static_cast<int>(totalArea * options.sizeMultiplier)),
                8, std::clamp(options.maxResolution, 8, maxSize));
        }

        /// The texels the UV1 unwrap covers, with their world point and normal.
        struct UvSurface
        {
            std::vector<Vector3> position;
            std::vector<Vector3> normal;
            std::vector<uint8_t> covered;
            std::vector<uint32_t> texels;   // covered texel indices, in rasterization order
            std::vector<float> texelSize;   // world length of a texel there
        };

        // The first triangle to reach a texel keeps it.
        UvSurface rasterizeUv1(const Mesh& target, const Matrix4& worldTransform, const int size)
        {
            const size_t texelCount = static_cast<size_t>(size) * size;
            UvSurface surface;
            surface.position.resize(texelCount);
            surface.normal.resize(texelCount);
            surface.covered.assign(texelCount, 0);
            surface.texelSize.assign(texelCount, 0.0f);

            forEachTriangle(target, [&](const Vertex& a, const Vertex& b, const Vertex& c) {
                const Vector3 wp[3] = {worldTransform.transformPoint(a.pos),
                                       worldTransform.transformPoint(b.pos),
                                       worldTransform.transformPoint(c.pos)};
                const Vector3 wn[3] = {a.nrm.transformNormal(worldTransform).normalized(),
                                       b.nrm.transformNormal(worldTransform).normalized(),
                                       c.nrm.transformNormal(worldTransform).normalized()};
                const float fs = static_cast<float>(size);
                const float px[3] = {a.u1 * fs, b.u1 * fs, c.u1 * fs};
                const float py[3] = {a.v1 * fs, b.v1 * fs, c.v1 * fs};

                const int minX = std::max(0, static_cast<int>(std::floor(std::min({px[0], px[1], px[2]}))) - 1);
                const int maxX = std::min(size - 1, static_cast<int>(std::ceil(std::max({px[0], px[1], px[2]}))) + 1);
                const int minY = std::max(0, static_cast<int>(std::floor(std::min({py[0], py[1], py[2]}))) - 1);
                const int maxY = std::min(size - 1, static_cast<int>(std::ceil(std::max({py[0], py[1], py[2]}))) + 1);

                const float area = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
                if (std::fabs(area) < 1e-8f) return;
                const float invArea = 1.0f / area;
                const float worldArea = (wp[1] - wp[0]).cross(wp[2] - wp[0]).length();
                const float texelSize = std::sqrt(worldArea / std::fabs(area));

                for (int y = minY; y <= maxY; ++y) {
                    for (int x = minX; x <= maxX; ++x) {
                        const float fx = static_cast<float>(x) + 0.5f;
                        const float fy = static_cast<float>(y) + 0.5f;
                        // barycentric of the pixel center in the UV-space triangle
                        const float w0 = ((px[1] - fx) * (py[2] - fy) - (px[2] - fx) * (py[1] - fy)) * invArea;
                        const float w1 = ((px[2] - fx) * (py[0] - fy) - (px[0] - fx) * (py[2] - fy)) * invArea;
                        const float w2 = 1.0f - w0 - w1;
                        constexpr float bias = -0.01f;   // slight conservative expansion
                        if (w0 < bias || w1 < bias || w2 < bias) continue;

                        const size_t idx = static_cast<size_t>(y) * size + x;
                        if (surface.covered[idx]) continue;
                        surface.position[idx] = wp[0] * w0 + wp[1] * w1 + wp[2] * w2;
                        surface.normal[idx] = (wn[0] * w0 + wn[1] * w1 + wn[2] * w2).normalized();
                        surface.covered[idx] = 1;
                        surface.texelSize[idx] = texelSize;
                        surface.texels.push_back(static_cast<uint32_t>(idx));
                    }
                }
            });
            return surface;
        }

        /// fn(begin, end) over [0, count) in threadCount contiguous chunks.
        template <typename Fn>
        void parallelFor(const size_t count, const size_t threadCount, const Fn& fn)
        {
            if (threadCount <= 1 || count == 0) {
                fn(size_t{0}, count);
                return;
            }
            std::vector<std::thread> pool;
            const size_t chunk = (count + threadCount - 1) / threadCount;
            for (size_t t = 0; t < threadCount; ++t) {
                const size_t b = t * chunk;
                const size_t e = std::min(count, b + chunk);
                if (b < e) pool.emplace_back(fn, b, e);
            }
            for (auto& th : pool) th.join();
        }

        /// Direct and ambient/AO lighting at a surface point, by rays against the occluder BVH.
        class TexelShader
        {
        public:
            TexelShader(const LightmapperBvh& bvh, const std::vector<Lightmapper::Light>& lights,
                const Lightmapper::Options& options)
                : _bvh(bvh), _lights(lights), _options(options) {}

            Color shade(const Vector3& P, const Vector3& N) const
            {
                const Vector3 origin = P + N * 1e-3f;
                Color lit(0.0f, 0.0f, 0.0f, 1.0f);
                for (const auto& light : _lights) {
                    addDirectLight(light, P, N, origin, lit);
                }

                // Ambient bake replaces the flat-ambient AO when it is on.
                float occlusion = 1.0f;
                if (_options.ambientBake && _options.ambientBakeNumSamples > 0) {
                    occlusion = ambientBakeOcclusion(origin, N);
                } else if (_options.ambientOcclusion && _options.aoSamples > 0) {
                    occlusion = hemisphereOcclusion(origin, N);
                }
                lit.r += (_options.ambient.r + _options.skyColor.r) * occlusion;
                lit.g += (_options.ambient.g + _options.skyColor.g) * occlusion;
                lit.b += (_options.ambient.b + _options.skyColor.b) * occlusion;
                return lit;
            }

        private:
            bool occluded(const Vector3& origin, const Vector3& dir, const float maxDist) const
            {
                return _bvh.anyHit(origin, dir, maxDist);
            }

            void addDirectLight(const Lightmapper::Light& light, const Vector3& P, const Vector3& N,
                const Vector3& origin, Color& lit) const
            {
                Vector3 L;
                float atten = 1.0f;
                if (light.type == LightType::LIGHTTYPE_DIRECTIONAL) {
                    L = (light.direction * -1.0f).normalized();
                } else {
                    Vector3 toLight = light.position - P;
                    const float dist = toLight.length();
                    if (dist < 1e-5f) return;
                    L = toLight * (1.0f / dist);
                    if (light.range > 0.0f) {
                        const float f = std::clamp(1.0f - dist / light.range, 0.0f, 1.0f);
                        atten = f * f;
                    }
                    if (light.type == LightType::LIGHTTYPE_SPOT) {
                        const float cd = (L * -1.0f).dot(light.direction.normalized());
                        const float spot = std::clamp((cd - light.outerConeCos) /
                            std::max(light.innerConeCos - light.outerConeCos, 1e-4f), 0.0f, 1.0f);
                        atten *= spot * spot;
                    }
                }
                const float ndl = std::max(N.dot(L), 0.0f);
                if (ndl <= 0.0f || atten <= 0.0f) return;

                const float reach = (light.type == LightType::LIGHTTYPE_DIRECTIONAL)
                    ? 1e6f : (light.position - P).length();
                const float visibility = light.castShadows ? shadowVisibility(light, origin, L, reach) : 1.0f;
                if (visibility <= 0.0f) return;

                const float s = ndl * atten * light.intensity * visibility;
                lit.r += light.color.r * s;
                lit.g += light.color.g * s;
                lit.b += light.color.b * s;
            }

            /// The unoccluded fraction of the light; a soft directional spreads its rays over a cone.
            float shadowVisibility(const Lightmapper::Light& light, const Vector3& origin, const Vector3& L,
                const float reach) const
            {
                const bool soft = light.type == LightType::LIGHTTYPE_DIRECTIONAL &&
                    light.bakeNumSamples > 1 && light.bakeArea > 0.0f;
                if (!soft) {
                    return occluded(origin, L, reach) ? 0.0f : 1.0f;
                }
                const Vector3 up = std::fabs(L.getY()) < 0.99f ? Vector3(0, 1, 0) : Vector3(1, 0, 0);
                const Vector3 tangent = up.cross(L).normalized();
                const Vector3 bitangent = L.cross(tangent);
                const float spread = std::tan(light.bakeArea * 0.5f *
                    std::numbers::pi_v<float> / 180.0f);
                int unshadowed = 0;
                for (int vs = 0; vs < light.bakeNumSamples; ++vs) {
                    float jx = 0.0f, jy = 0.0f;
                    if (vs > 0) {
                        circlePointDeterministic(jx, jy, vs, light.bakeNumSamples);
                    }
                    const Vector3 dir = (L + tangent * (jx * spread) +
                        bitangent * (jy * spread)).normalized();
                    if (!occluded(origin, dir, reach)) ++unshadowed;
                }
                return static_cast<float>(unshadowed) / static_cast<float>(light.bakeNumSamples);
            }

            // N occlusion rays over the top `spherePart`, weighted by N.L like N virtual directionals, then
            // shaped by contrast and brightness.
            float ambientBakeOcclusion(const Vector3& origin, const Vector3& N) const
            {
                float weight = 0.0f;
                float visible = 0.0f;
                for (int as = 0; as < _options.ambientBakeNumSamples; ++as) {
                    const Vector3 dir = spherePointDeterministic(as, _options.ambientBakeNumSamples,
                        std::clamp(_options.ambientBakeSpherePart, 0.01f, 1.0f));
                    const float ndl = N.dot(dir);
                    if (ndl <= 0.0f) continue;
                    weight += ndl;
                    if (!occluded(origin, dir, _options.aoRadius)) {
                        visible += ndl;
                    }
                }
                float ambientOcclusion = weight > 0.0f ? visible / weight : 1.0f;

                // contrast around 0.5, then brightness, then saturate
                ambientOcclusion = ((ambientOcclusion - 0.5f) *
                    std::max(_options.ambientBakeOcclusionContrast + 1.0f, 0.0f)) + 0.5f;
                return std::clamp(ambientOcclusion + _options.ambientBakeOcclusionBrightness, 0.0f, 1.0f);
            }

            /// Cosine-weighted hemisphere, low-discrepancy samples.
            float hemisphereOcclusion(const Vector3& origin, const Vector3& N) const
            {
                const Vector3 up = std::fabs(N.getY()) < 0.99f ? Vector3(0, 1, 0) : Vector3(1, 0, 0);
                const Vector3 tangent = up.cross(N).normalized();
                const Vector3 bitangent = N.cross(tangent);
                int unoccluded = 0;
                for (int s = 0; s < _options.aoSamples; ++s) {
                    const float u1 = (static_cast<float>(s) + 0.5f) / static_cast<float>(_options.aoSamples);
                    const float u2 = radicalInverse2(static_cast<uint32_t>(s) + 1u);
                    const float r = std::sqrt(u1);
                    const float phi = 2.0f * std::numbers::pi_v<float> * u2;
                    const float x = r * std::cos(phi);
                    const float y = r * std::sin(phi);
                    const float z = std::sqrt(std::max(0.0f, 1.0f - u1));
                    const Vector3 dir = (tangent * x + bitangent * y + N * z).normalized();
                    if (!occluded(origin, dir, _options.aoRadius)) ++unoccluded;
                }
                return static_cast<float>(unoccluded) / static_cast<float>(_options.aoSamples);
            }

            const LightmapperBvh& _bvh;
            const std::vector<Lightmapper::Light>& _lights;
            const Lightmapper::Options& _options;
        };

        // Bilateral denoise (filterRange spatially, filterSmoothness on intensity) over covered texels
        // only, so before dilation.
        void bilateralFilter(std::vector<Vector3>& accum, const UvSurface& surface, const int size,
            const Lightmapper::Options& options, const size_t threadCount)
        {
            const float sigmaSpace = std::max(options.filterRange, 0.01f);
            const float sigmaValue = std::max(options.filterSmoothness, 0.01f);
            const int radius = std::clamp(static_cast<int>(std::ceil(sigmaSpace)), 1, 7);
            const float invTwoSigmaSpaceSq = 1.0f / (2.0f * sigmaSpace * sigmaSpace);
            const float invTwoSigmaValueSq = 1.0f / (2.0f * sigmaValue * sigmaValue);

            std::vector<Vector3> filtered = accum;
            parallelFor(surface.texels.size(), threadCount, [&](const size_t begin, const size_t end) {
                for (size_t w = begin; w < end; ++w) {
                    const uint32_t idx = surface.texels[w];
                    const int cx = static_cast<int>(idx % static_cast<size_t>(size));
                    const int cy = static_cast<int>(idx / static_cast<size_t>(size));
                    const Vector3 center = accum[idx];

                    Vector3 sum(0, 0, 0);
                    float weightSum = 0.0f;
                    for (int dy = -radius; dy <= radius; ++dy) {
                        const int y = cy + dy;
                        if (y < 0 || y >= size) continue;
                        for (int dx = -radius; dx <= radius; ++dx) {
                            const int x = cx + dx;
                            if (x < 0 || x >= size) continue;
                            const size_t nIdx = static_cast<size_t>(y) * size + x;
                            if (!surface.covered[nIdx]) continue;

                            const Vector3 sample = accum[nIdx];
                            const Vector3 delta = sample - center;
                            const float spatial = static_cast<float>(dx * dx + dy * dy) * invTwoSigmaSpaceSq;
                            const float range = delta.lengthSquared() * invTwoSigmaValueSq;
                            const float weight = std::exp(-(spatial + range));
                            sum = sum + sample * weight;
                            weightSum += weight;
                        }
                    }
                    if (weightSum > 0.0f) {
                        filtered[idx] = sum * (1.0f / weightSum);
                    }
                }
            });
            accum.swap(filtered);
        }

        // Fills seams: each pass gives every uncovered texel the mean of its covered 8-neighbours.
        std::vector<uint8_t> dilateSeams(std::vector<Vector3>& accum, std::vector<uint8_t> covered, const int size,
            const int iterations)
        {
            for (int iter = 0; iter < iterations; ++iter) {
                std::vector<Vector3> next = accum;
                std::vector<uint8_t> nextCov = covered;
                for (int y = 0; y < size; ++y) {
                    for (int x = 0; x < size; ++x) {
                        const size_t idx = static_cast<size_t>(y) * size + x;
                        if (covered[idx]) continue;
                        Vector3 sum(0, 0, 0);
                        int n = 0;
                        for (int dy = -1; dy <= 1; ++dy) {
                            for (int dx = -1; dx <= 1; ++dx) {
                                const int nx = x + dx, ny = y + dy;
                                if (nx < 0 || ny < 0 || nx >= size || ny >= size) continue;
                                const size_t nidx = static_cast<size_t>(ny) * size + nx;
                                if (covered[nidx]) { sum = sum + accum[nidx]; ++n; }
                            }
                        }
                        if (n > 0) { next[idx] = sum * (1.0f / static_cast<float>(n)); nextCov[idx] = 1; }
                    }
                }
                accum.swap(next);
                covered.swap(nextCov);
            }
            return covered;
        }

        /**
         * Drops the texels buried under other geometry from the coverage: a quarter of short probe
         * rays meeting a back face within eight texels, or every one meeting something within two. Such a
         * texel (under a leaf lying on a roof, inside a wall) bakes black, and the bilinear lookup
         * of its visible neighbours would bleed that black around the cover.
         */
        std::vector<uint8_t> dropBuriedTexels(const LightmapperBvh& bvh, const std::vector<BvhTriangle>& triangles,
            UvSurface& surface, const size_t threadCount)
        {
            constexpr int kProbes = 16;
            std::vector<uint8_t> buried(surface.covered.size(), 0);
            parallelFor(surface.texels.size(), threadCount, [&](const size_t begin, const size_t end) {
                for (size_t w = begin; w < end; ++w) {
                    const uint32_t idx = surface.texels[w];
                    const Vector3& N = surface.normal[idx];
                    const Vector3 origin = surface.position[idx] + N * 1e-3f;
                    const float near = 2.0f * surface.texelSize[idx];
                    const float reach = 8.0f * surface.texelSize[idx];
                    const Vector3 helper = std::fabs(N.getY()) < 0.99f ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(1.0f, 0.0f, 0.0f);
                    const Vector3 tangent = helper.cross(N).normalized();
                    const Vector3 bitangent = N.cross(tangent);
                    int close = 0;
                    int back = 0;
                    for (int i = 0; i < kProbes; ++i) {
                        // The top half of a Fibonacci sphere, y along the normal.
                        const Vector3 local = spherePointDeterministic(i, kProbes * 2, 1.0f);
                        const Vector3 dir = tangent * local.getX() + N * local.getY() + bitangent * local.getZ();
                        BvhHit hit;
                        if (!bvh.closestHit(origin, dir, reach, hit)) continue;
                        close += hit.t < near ? 1 : 0;
                        const BvhTriangle& tri = triangles[hit.triangle];
                        if ((tri.b - tri.a).cross(tri.c - tri.a).dot(dir) > 0.0f) ++back;
                    }
                    if (back * 4 > kProbes || close == kProbes) {
                        buried[idx] = 1;
                    }
                }
            });
            std::vector<uint32_t> kept;
            kept.reserve(surface.texels.size());
            for (const uint32_t idx : surface.texels) {
                if (buried[idx]) {
                    surface.covered[idx] = 0;
                } else {
                    kept.push_back(idx);
                }
            }
            surface.texels = std::move(kept);
            return buried;
        }

        /// Gives the buried texels the dilate did not reach the light of the nearest covered ones.
        void fillBuriedTexels(std::vector<Vector3>& accum, const std::vector<uint8_t>& covered,
            const std::vector<uint8_t>& buried, const int size)
        {
            bool any = false;
            for (size_t i = 0; i < buried.size() && !any; ++i) any = buried[i] && !covered[i];
            if (!any) return;
            LightmapImage image;
            image.width = size;
            image.height = size;
            image.rgba.assign(accum.size() * 4, 0.0f);
            for (size_t i = 0; i < accum.size(); ++i) {
                image.rgba[i * 4 + 0] = accum[i].getX();
                image.rgba[i * 4 + 1] = accum[i].getY();
                image.rgba[i * 4 + 2] = accum[i].getZ();
                image.rgba[i * 4 + 3] = covered[i] ? 1.0f : 0.0f;
            }
            fillLightmapGutters(image);
            for (size_t i = 0; i < accum.size(); ++i) {
                if (buried[i] && !covered[i]) {
                    accum[i] = Vector3(image.rgba[i * 4], image.rgba[i * 4 + 1], image.rgba[i * 4 + 2]);
                }
            }
        }

        std::vector<uint8_t> encodeLightmapPixels(const std::vector<Vector3>& accum)
        {
            std::vector<uint8_t> pixels(accum.size() * 4);
            for (size_t i = 0; i < accum.size(); ++i) {
                pixels[i * 4 + 0] = toLightmapByte(accum[i].getX());
                pixels[i * 4 + 1] = toLightmapByte(accum[i].getY());
                pixels[i * 4 + 2] = toLightmapByte(accum[i].getZ());
                pixels[i * 4 + 3] = 255;
            }
            return pixels;
        }

        std::shared_ptr<Texture> createLightmapTexture(GraphicsDevice* device, const int size,
            const std::vector<uint8_t>& pixels)
        {
            TextureOptions texOptions;
            texOptions.name = "lightmap";
            texOptions.profilerHint = TexHint::TEXHINT_LIGHTMAP;
            texOptions.width = static_cast<uint32_t>(size);
            texOptions.height = static_cast<uint32_t>(size);
            texOptions.format = PixelFormat::PIXELFORMAT_RGBA8;
            texOptions.mipmaps = false;
            texOptions.minFilter = FilterMode::FILTER_LINEAR;
            texOptions.magFilter = FilterMode::FILTER_LINEAR;
            auto texture = std::make_shared<Texture>(device, texOptions);
            texture->setLevelData(0, pixels.data(), pixels.size());
            texture->upload();
            return texture;
        }
    }

    namespace
    {
        struct BakedTarget
        {
            int size = 0;
            UvSurface surface;
            std::vector<Vector3> accum;
            std::vector<uint8_t> buried;
        };

        bool sameTransform(const Matrix4& a, const Matrix4& b)
        {
            for (int col = 0; col < 4; ++col) {
                for (int row = 0; row < 4; ++row) {
                    if (a.getElement(col, row) != b.getElement(col, row)) return false;
                }
            }
            return true;
        }

        // Adds the bounces to the baked texels: the targets reflect their bake, the other occluders
        // the light the shader computes where a ray hits them.
        void addBounces(const std::span<const Lightmapper::Target> targets,
            const std::vector<Lightmapper::Target>& occluders, std::vector<BakedTarget>& baked,
            const TexelShader& shader, const Lightmapper::Options& options)
        {
            std::vector<LightmapImage> images(targets.size());
            std::vector<LightmapBounceSurface> surfaces;
            std::vector<size_t> surfaceTarget;   // the target of each lightmapped surface
            LightmapAlbedoMapCache maps;
            for (size_t t = 0; t < targets.size(); ++t) {
                const BakedTarget& b = baked[t];
                LightmapBounceSurface surface;
                if (b.size <= 0 || !makeLightmapBounceSurface(*targets[t].mesh, targets[t].worldTransform,
                        targets[t].material, surface, &maps)) {
                    continue;
                }
                LightmapImage& image = images[t];
                image.width = b.size;
                image.height = b.size;
                image.rgba.assign(b.accum.size() * 4, 0.0f);
                for (size_t i = 0; i < b.accum.size(); ++i) {
                    image.rgba[i * 4 + 0] = b.accum[i].getX();
                    image.rgba[i * 4 + 1] = b.accum[i].getY();
                    image.rgba[i * 4 + 2] = b.accum[i].getZ();
                    image.rgba[i * 4 + 3] = b.surface.covered[i] ? 1.0f : 0.0f;
                }
                surface.lightmap = &image;
                surfaces.push_back(std::move(surface));
                surfaceTarget.push_back(t);
            }
            const size_t lightmapped = surfaces.size();
            if (lightmapped == 0) return;

            // An occluder that is also a target is that target's surface already.
            const auto incident = [&shader](const Vector3& position, const Vector3& normal) {
                const Color lit = shader.shade(position, normal);
                return std::array<float, 3>{lit.r, lit.g, lit.b};
            };
            for (const Lightmapper::Target& occluder : occluders) {
                const bool isTarget = std::any_of(targets.begin(), targets.end(), [&](const Lightmapper::Target& t) {
                    return t.mesh == occluder.mesh && sameTransform(t.worldTransform, occluder.worldTransform);
                });
                LightmapBounceSurface surface;
                if (isTarget || !occluder.mesh ||
                    !makeLightmapBounceSurface(*occluder.mesh, occluder.worldTransform, occluder.material, surface, &maps)) {
                    continue;
                }
                surface.incident = incident;
                surfaces.push_back(std::move(surface));
            }

            LightmapBounceOptions bounceOptions;
            bounceOptions.bounces = options.bounces;
            bounceOptions.samples = std::max(1, options.bounceSamples);
            const LightmapBounceStats stats = addLightmapBounces(surfaces, bounceOptions);
            for (size_t s = 0; s < lightmapped; ++s) {
                BakedTarget& b = baked[surfaceTarget[s]];
                const LightmapImage& image = images[surfaceTarget[s]];
                for (size_t i = 0; i < b.accum.size(); ++i) {
                    if (b.surface.covered[i]) {
                        b.accum[i] = Vector3(image.rgba[i * 4], image.rgba[i * 4 + 1], image.rgba[i * 4 + 2]);
                    }
                }
            }
            spdlog::info("Lightmapper: {} bounce(s) over {} target(s) and {} other occluder(s): {} texels, {} rays",
                options.bounces, lightmapped, surfaces.size() - lightmapped, stats.texels, stats.rays);
        }
    }

    std::shared_ptr<Texture> Lightmapper::bake(const Mesh& target, const Matrix4& worldTransform,
        const Options& options)
    {
        const Target one{&target, worldTransform, nullptr};
        return bake(std::span<const Target>(&one, 1), options).front();
    }

    std::vector<std::shared_ptr<Texture>> Lightmapper::bake(const std::span<const Target> targets,
        const Options& options)
    {
        std::vector<std::shared_ptr<Texture>> textures(targets.size());
        if (!_device) return textures;

        // 4-wide SIMD BVH for the any-hit queries.
        std::vector<BvhTriangle> triangles;
        triangles.reserve(_occluders.size());
        for (const auto& t : _occluders) triangles.push_back({t.a, t.b, t.c});
        LightmapperBvh bvh;
        bvh.build(triangles);
        const TexelShader shader(bvh, _lights, options);
        const unsigned hw = std::max(1u, std::thread::hardware_concurrency());

        std::vector<BakedTarget> baked(targets.size());
        for (size_t t = 0; t < targets.size(); ++t) {
            if (!targets[t].mesh) continue;
            const Mesh& target = *targets[t].mesh;
            BakedTarget& b = baked[t];
            b.size = resolveLightmapSize(target, targets[t].worldTransform, options, _device->maxTextureSize());
            b.surface = rasterizeUv1(target, targets[t].worldTransform, b.size);
            const size_t threadCount = std::min<size_t>(hw, std::max<size_t>(1, b.surface.texels.size() / 1024 + 1));
            b.buried = dropBuriedTexels(bvh, triangles, b.surface, threadCount);

            // Shade the covered texels in parallel.
            b.accum.assign(static_cast<size_t>(b.size) * b.size, Vector3(0, 0, 0));
            parallelFor(b.surface.texels.size(), threadCount, [&](const size_t begin, const size_t end) {
                for (size_t w = begin; w < end; ++w) {
                    const uint32_t idx = b.surface.texels[w];
                    const Color lit = shader.shade(b.surface.position[idx], b.surface.normal[idx]);
                    b.accum[idx] = Vector3(lit.r, lit.g, lit.b);
                }
            });
            if (options.filterEnabled && !b.surface.texels.empty()) {
                bilateralFilter(b.accum, b.surface, b.size, options, threadCount);
            }
        }

        if (options.bounces > 0) {
            addBounces(targets, _occluderMeshes, baked, shader, options);
        }

        for (size_t t = 0; t < targets.size(); ++t) {
            BakedTarget& b = baked[t];
            if (b.size <= 0) continue;
            const std::vector<uint8_t> dilated = dilateSeams(b.accum, b.surface.covered, b.size, options.dilatePixels);
            fillBuriedTexels(b.accum, dilated, b.buried, b.size);
            textures[t] = createLightmapTexture(_device, b.size, encodeLightmapPixels(b.accum));
            spdlog::info("Lightmapper: baked {}x{} lightmap ({} lights, {} occluder tris, AO {}, {} bounce(s))",
                b.size, b.size, _lights.size(), _occluders.size(), options.ambientOcclusion, options.bounces);
        }
        return textures;
    }
}

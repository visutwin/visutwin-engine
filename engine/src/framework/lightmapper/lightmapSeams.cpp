// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.12.2026
//
#include "lightmapSeams.h"
#include "core/hash.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace visutwin::canvas
{
    namespace
    {
        struct PositionKey
        {
            std::array<uint32_t, 3> bits{};
            bool operator==(const PositionKey&) const = default;
        };

        struct PositionKeyHash
        {
            size_t operator()(const PositionKey& key) const
            {
                uint64_t h = kFnv1aOffsetBasis;
                for (const uint32_t b : key.bits) {
                    h = fnv1aMix(h, b);
                }
                return static_cast<size_t>(h);
            }
        };

        uint32_t floatBits(const float value)
        {
            const float canonical = value + 0.0f;   // -0 welds with +0
            uint32_t bits = 0;
            std::memcpy(&bits, &canonical, sizeof(bits));
            return bits;
        }

        struct HalfEdge
        {
            uint64_t key = 0;
            uint32_t from = 0;      // welded points
            uint32_t to = 0;
            uint32_t vertexFrom = 0;
            uint32_t vertexTo = 0;
        };

        bool sameUv(const PackedVertex& a, const PackedVertex& b)
        {
            return std::abs(a.u1 - b.u1) <= 1e-6f && std::abs(a.v1 - b.v1) <= 1e-6f;
        }

        float normalCosineOf(const PackedVertex& a, const PackedVertex& b)
        {
            const float la = std::sqrt(a.nx * a.nx + a.ny * a.ny + a.nz * a.nz);
            const float lb = std::sqrt(b.nx * b.nx + b.ny * b.ny + b.nz * b.nz);
            if (!(la > 0.0f) || !(lb > 0.0f)) {
                return -1.0f;
            }
            return (a.nx * b.nx + a.ny * b.ny + a.nz * b.nz) / (la * lb);
        }

        // The four texels a bilinear sample at `uv` reads, and their weights.
        struct Footprint
        {
            std::array<int, 4> texel{};
            std::array<float, 4> weight{};
        };

        Footprint footprintAt(const float u, const float v, const int width, const int height)
        {
            const float fx = u * static_cast<float>(width) - 0.5f;
            const float fy = v * static_cast<float>(height) - 0.5f;
            const float x0 = std::floor(fx);
            const float y0 = std::floor(fy);
            const float tx = fx - x0;
            const float ty = fy - y0;
            const auto clampX = [&](const float x) { return std::clamp(static_cast<int>(x), 0, width - 1); };
            const auto clampY = [&](const float y) { return std::clamp(static_cast<int>(y), 0, height - 1); };
            const int xa = clampX(x0), xb = clampX(x0 + 1.0f);
            const int ya = clampY(y0), yb = clampY(y0 + 1.0f);
            return {{ya * width + xa, ya * width + xb, yb * width + xa, yb * width + xb},
                {(1.0f - tx) * (1.0f - ty), tx * (1.0f - ty), (1.0f - tx) * ty, tx * ty}};
        }

        // One constraint: the first side's sample minus the second's, over unknown indices.
        struct Constraint
        {
            std::array<int, 8> unknown{};
            std::array<float, 8> coefficient{};
        };

        struct Level
        {
            int width = 0;
            int height = 0;
            std::vector<float> rgb;        // 3 per texel
            std::vector<uint8_t> defined;
        };
    }

    std::vector<LightmapSeam> findLightmapSeams(const std::span<const PackedVertex> vertices,
        const std::span<const uint32_t> indices, const float normalCosine)
    {
        std::vector<uint32_t> welds;
        welds.reserve(vertices.size());
        std::unordered_map<PositionKey, uint32_t, PositionKeyHash> unique;
        unique.reserve(vertices.size());
        for (const PackedVertex& v : vertices) {
            const PositionKey key{{floatBits(v.px), floatBits(v.py), floatBits(v.pz)}};
            welds.push_back(unique.try_emplace(key, static_cast<uint32_t>(unique.size())).first->second);
        }

        const size_t cornerCount = (indices.empty() ? vertices.size() : indices.size()) / 3 * 3;
        std::vector<HalfEdge> edges;
        edges.reserve(cornerCount);
        for (size_t f = 0; f < cornerCount; f += 3) {
            std::array<uint32_t, 3> corner{};
            bool valid = true;
            for (size_t j = 0; j < 3; ++j) {
                corner[j] = indices.empty() ? static_cast<uint32_t>(f + j) : indices[f + j];
                valid = valid && corner[j] < vertices.size();
            }
            if (!valid) {
                continue;
            }
            const PackedVertex& p = vertices[corner[0]];
            const PackedVertex& q = vertices[corner[1]];
            const PackedVertex& r = vertices[corner[2]];
            const float uvArea = (q.u1 - p.u1) * (r.v1 - p.v1) - (q.v1 - p.v1) * (r.u1 - p.u1);
            if (!(std::abs(uvArea) > 1e-12f)) {
                continue;
            }
            for (size_t j = 0; j < 3; ++j) {
                const uint32_t vertexFrom = corner[j];
                const uint32_t vertexTo = corner[(j + 1) % 3];
                const uint32_t from = welds[vertexFrom];
                const uint32_t to = welds[vertexTo];
                if (from == to) {
                    continue;
                }
                const uint64_t key = (static_cast<uint64_t>(std::min(from, to)) << 32) | std::max(from, to);
                edges.push_back({key, from, to, vertexFrom, vertexTo});
            }
        }
        std::stable_sort(edges.begin(), edges.end(), [](const HalfEdge& a, const HalfEdge& b) { return a.key < b.key; });

        std::vector<LightmapSeam> seams;
        std::vector<uint8_t> used(edges.size(), 0);
        for (size_t begin = 0; begin < edges.size();) {
            size_t end = begin + 1;
            while (end < edges.size() && edges[end].key == edges[begin].key) {
                ++end;
            }
            for (size_t i = begin; i < end; ++i) {
                if (used[i]) {
                    continue;
                }
                const HalfEdge& x = edges[i];
                // The opposite half-edge whose normals agree best: the other side of this surface.
                size_t best = end;
                float bestCosine = -2.0f;
                for (size_t k = i + 1; k < end; ++k) {
                    const HalfEdge& y = edges[k];
                    if (used[k] || y.from != x.to || y.to != x.from) {
                        continue;
                    }
                    const float cosine = std::min(normalCosineOf(vertices[x.vertexFrom], vertices[y.vertexTo]),
                        normalCosineOf(vertices[x.vertexTo], vertices[y.vertexFrom]));
                    if (cosine > bestCosine) {
                        bestCosine = cosine;
                        best = k;
                    }
                }
                if (best == end) {
                    continue;
                }
                used[i] = used[best] = 1;
                const HalfEdge& y = edges[best];
                const PackedVertex& a = vertices[x.vertexFrom];
                const PackedVertex& b = vertices[x.vertexTo];
                const PackedVertex& c = vertices[y.vertexTo];     // the same point as a
                const PackedVertex& d = vertices[y.vertexFrom];   // the same point as b
                if (bestCosine < normalCosine || (sameUv(a, c) && sameUv(b, d))) {
                    continue;
                }
                seams.push_back({{a.u1, a.v1}, {b.u1, b.v1}, {c.u1, c.v1}, {d.u1, d.v1}});
            }
            begin = end;
        }
        return seams;
    }

    void fillLightmapGutters(LightmapImage& image)
    {
        if (!image.valid()) {
            return;
        }
        std::vector<Level> levels;
        {
            Level base;
            base.width = image.width;
            base.height = image.height;
            const size_t count = static_cast<size_t>(base.width) * base.height;
            base.rgb.resize(count * 3);
            base.defined.resize(count);
            for (size_t i = 0; i < count; ++i) {
                base.defined[i] = image.rgba[i * 4 + 3] > 0.0f ? 1 : 0;
                for (size_t c = 0; c < 3; ++c) {
                    base.rgb[i * 3 + c] = base.defined[i] ? image.rgba[i * 4 + c] : 0.0f;
                }
            }
            levels.push_back(std::move(base));
        }
        // Push: each level averages the defined texels of the one below.
        while (levels.back().width > 1 || levels.back().height > 1) {
            const Level& fine = levels.back();
            Level coarse;
            coarse.width = (fine.width + 1) / 2;
            coarse.height = (fine.height + 1) / 2;
            const size_t count = static_cast<size_t>(coarse.width) * coarse.height;
            coarse.rgb.assign(count * 3, 0.0f);
            coarse.defined.assign(count, 0);
            for (int y = 0; y < coarse.height; ++y) {
                for (int x = 0; x < coarse.width; ++x) {
                    std::array<float, 3> sum{};
                    int n = 0;
                    for (int dy = 0; dy < 2; ++dy) {
                        for (int dx = 0; dx < 2; ++dx) {
                            const int fx = x * 2 + dx;
                            const int fy = y * 2 + dy;
                            if (fx >= fine.width || fy >= fine.height) {
                                continue;
                            }
                            const size_t source = static_cast<size_t>(fy) * fine.width + fx;
                            if (fine.defined[source]) {
                                for (size_t c = 0; c < 3; ++c) {
                                    sum[c] += fine.rgb[source * 3 + c];
                                }
                                ++n;
                            }
                        }
                    }
                    if (n > 0) {
                        const size_t target = static_cast<size_t>(y) * coarse.width + x;
                        coarse.defined[target] = 1;
                        for (size_t c = 0; c < 3; ++c) {
                            coarse.rgb[target * 3 + c] = sum[c] / static_cast<float>(n);
                        }
                    }
                }
            }
            levels.push_back(std::move(coarse));
        }
        if (!levels.back().defined[0]) {
            return;
        }
        // Pull: an undefined texel takes the level above, filtered; that level is whole by then.
        for (size_t l = levels.size() - 1; l-- > 0;) {
            Level& fine = levels[l];
            const Level& coarse = levels[l + 1];
            for (int y = 0; y < fine.height; ++y) {
                for (int x = 0; x < fine.width; ++x) {
                    const size_t target = static_cast<size_t>(y) * fine.width + x;
                    if (fine.defined[target]) {
                        continue;
                    }
                    const Footprint footprint = footprintAt((static_cast<float>(x) + 0.5f) / (2.0f * coarse.width),
                        (static_cast<float>(y) + 0.5f) / (2.0f * coarse.height), coarse.width, coarse.height);
                    for (size_t c = 0; c < 3; ++c) {
                        float value = 0.0f;
                        for (size_t k = 0; k < 4; ++k) {
                            value += footprint.weight[k] * coarse.rgb[static_cast<size_t>(footprint.texel[k]) * 3 + c];
                        }
                        fine.rgb[target * 3 + c] = value;
                    }
                }
            }
            // Marked after the pass, so every fill of a level reads the level above only.
            if (l > 0) {
                std::fill(fine.defined.begin(), fine.defined.end(), uint8_t{1});
            }
        }
        const Level& base = levels.front();
        for (size_t i = 0; i < base.defined.size(); ++i) {
            if (!base.defined[i]) {
                for (size_t c = 0; c < 3; ++c) {
                    image.rgba[i * 4 + c] = base.rgb[i * 3 + c];
                }
                image.rgba[i * 4 + 3] = 0.0f;
            }
        }
    }

    int stitchLightmapSeams(LightmapImage& image, const std::span<const LightmapSeam> seams,
        const LightmapStitchOptions& options)
    {
        if (!image.valid() || seams.empty()) {
            return 0;
        }
        const int width = image.width;
        const int height = image.height;

        // A texel outside the charts starts from its neighbourhood's values, not from black.
        LightmapImage start = image;
        fillLightmapGutters(start);

        std::vector<int32_t> unknownOf(static_cast<size_t>(width) * height, -1);
        std::vector<int> texelOf;
        std::vector<Constraint> constraints;
        const auto unknown = [&](const int texel) {
            int32_t& index = unknownOf[static_cast<size_t>(texel)];
            if (index < 0) {
                index = static_cast<int32_t>(texelOf.size());
                texelOf.push_back(texel);
            }
            return index;
        };
        const float samplesPerTexel = std::max(options.samplesPerTexel, 0.25f);
        for (const LightmapSeam& seam : seams) {
            const auto texels = [&](const std::array<float, 2>& p, const std::array<float, 2>& q) {
                return std::hypot((q[0] - p[0]) * static_cast<float>(width), (q[1] - p[1]) * static_cast<float>(height));
            };
            const float span = std::max(texels(seam.a, seam.b), texels(seam.c, seam.d));
            const int samples = std::clamp(static_cast<int>(std::ceil(span * samplesPerTexel)), 1, 1 << 16);
            for (int i = 0; i < samples; ++i) {
                const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(samples);
                const Footprint first = footprintAt(seam.a[0] + (seam.b[0] - seam.a[0]) * t,
                    seam.a[1] + (seam.b[1] - seam.a[1]) * t, width, height);
                const Footprint second = footprintAt(seam.c[0] + (seam.d[0] - seam.c[0]) * t,
                    seam.c[1] + (seam.d[1] - seam.c[1]) * t, width, height);
                if (first.texel == second.texel) {
                    continue;   // both sides read the same texels: nothing to reconcile
                }
                Constraint constraint;
                for (size_t k = 0; k < 4; ++k) {
                    constraint.unknown[k] = unknown(first.texel[k]);
                    constraint.coefficient[k] = first.weight[k];
                    constraint.unknown[k + 4] = unknown(second.texel[k]);
                    constraint.coefficient[k + 4] = -second.weight[k];
                }
                constraints.push_back(constraint);
            }
        }
        const size_t count = texelOf.size();
        if (count == 0) {
            return 0;
        }

        std::vector<float> keep(count);
        for (size_t i = 0; i < count; ++i) {
            const bool covered = image.rgba[static_cast<size_t>(texelOf[i]) * 4 + 3] > 0.0f;
            keep[i] = std::max(covered ? options.coveredWeight : options.paddingWeight, 1e-6f);
        }

        // (keep + C^T C) x = keep x0 by conjugate gradients, a channel at a time.
        std::vector<double> x(count), x0(count), r(count), p(count), ap(count), lo(count), hi(count);
        const auto apply = [&](const std::vector<double>& in, std::vector<double>& out) {
            for (size_t i = 0; i < count; ++i) {
                out[i] = keep[i] * in[i];
            }
            for (const Constraint& c : constraints) {
                double residual = 0.0;
                for (size_t k = 0; k < 8; ++k) {
                    residual += c.coefficient[k] * in[static_cast<size_t>(c.unknown[k])];
                }
                for (size_t k = 0; k < 8; ++k) {
                    out[static_cast<size_t>(c.unknown[k])] += c.coefficient[k] * residual;
                }
            }
        };
        for (size_t channel = 0; channel < 3; ++channel) {
            for (size_t i = 0; i < count; ++i) {
                x0[i] = start.rgba[static_cast<size_t>(texelOf[i]) * 4 + channel];
                lo[i] = hi[i] = x0[i];
            }
            // The range each texel may end in: what its seams sample on either side now.
            for (const Constraint& c : constraints) {
                double first = 0.0;
                double second = 0.0;
                for (size_t k = 0; k < 4; ++k) {
                    first += c.coefficient[k] * x0[static_cast<size_t>(c.unknown[k])];
                    second -= c.coefficient[k + 4] * x0[static_cast<size_t>(c.unknown[k + 4])];
                }
                for (size_t k = 0; k < 8; ++k) {
                    const auto u = static_cast<size_t>(c.unknown[k]);
                    lo[u] = std::min({lo[u], first, second});
                    hi[u] = std::max({hi[u], first, second});
                }
            }

            x = x0;
            apply(x, ap);
            double rr = 0.0;
            for (size_t i = 0; i < count; ++i) {
                r[i] = keep[i] * x0[i] - ap[i];
                p[i] = r[i];
                rr += r[i] * r[i];
            }
            const double tolerance = rr * 1e-12;
            for (int iteration = 0; iteration < options.iterations && rr > tolerance && rr > 0.0; ++iteration) {
                apply(p, ap);
                double pap = 0.0;
                for (size_t i = 0; i < count; ++i) {
                    pap += p[i] * ap[i];
                }
                if (!(pap > 0.0)) {
                    break;
                }
                const double alpha = rr / pap;
                double next = 0.0;
                for (size_t i = 0; i < count; ++i) {
                    x[i] += alpha * p[i];
                    r[i] -= alpha * ap[i];
                    next += r[i] * r[i];
                }
                const double beta = next / rr;
                rr = next;
                for (size_t i = 0; i < count; ++i) {
                    p[i] = r[i] + beta * p[i];
                }
            }
            for (size_t i = 0; i < count; ++i) {
                const double value = std::clamp(x[i], lo[i], hi[i]);
                image.rgba[static_cast<size_t>(texelOf[i]) * 4 + channel] =
                    static_cast<float>(std::isfinite(value) ? value : x0[i]);
            }
        }
        for (const int texel : texelOf) {
            float& alpha = image.rgba[static_cast<size_t>(texel) * 4 + 3];
            if (!(alpha > 0.0f)) {
                alpha = 1.0f;
            }
        }
        return static_cast<int>(count);
    }
}

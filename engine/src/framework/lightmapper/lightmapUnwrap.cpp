// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.12.2026
//
#include "lightmapUnwrap.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "framework/batching/batchSplit.h"
#include "framework/components/render/renderComponent.h"
#include "framework/entity.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "core/hash.h"

namespace visutwin::canvas
{
    namespace
    {
        // The charting runs in double: a chart is validated before it is rounded to the atlas.
        struct Vec3d
        {
            double x = 0.0;
            double y = 0.0;
            double z = 0.0;
        };

        Vec3d operator-(const Vec3d& a, const Vec3d& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
        Vec3d operator+(const Vec3d& a, const Vec3d& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
        Vec3d operator*(const Vec3d& a, const double s) { return {a.x * s, a.y * s, a.z * s}; }
        double dot(const Vec3d& a, const Vec3d& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        Vec3d cross(const Vec3d& a, const Vec3d& b)
        {
            return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        }
        double length(const Vec3d& a) { return std::sqrt(dot(a, a)); }
        Vec3d normalized(const Vec3d& a)
        {
            const double l = length(a);
            return l > 0.0 ? a * (1.0 / l) : Vec3d{};
        }

        using Vec2d = std::array<double, 2>;
        using Triangle = std::array<uint32_t, 3>;

        double cross2(const Vec2d& a, const Vec2d& b, const Vec2d& c)
        {
            return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        }

        struct Face
        {
            std::array<uint32_t, 3> vertices{};
            std::array<uint32_t, 3> welds{};
            // Across edge j (corner j to j + 1), or -1 at a border.
            std::array<int32_t, 3> neighbors{-1, -1, -1};
            Vec3d normal;
            double area = 0.0;
            bool ignored = false;
        };

        struct Surface
        {
            std::vector<Vec3d> points;      // per source vertex, scaled
            std::vector<uint32_t> welds;    // per source vertex, its point of the surface
            std::vector<Face> faces;
        };

        struct ChartData
        {
            std::vector<uint32_t> faces;
            std::vector<Triangle> triangles;            // parallel to faces, over uv
            std::unordered_map<uint32_t, uint32_t> local;   // weld to index of uv
            std::vector<Vec2d> uv;                      // world units, from the chart's corner
            double width = 0.0;
            double height = 0.0;
            // Texels per unit along each axis: the atlas density, more for a chart under the minimum.
            double densityX = 0.0;
            double densityY = 0.0;
            LightmapUnwrap::Chart cell;
        };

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
            uint32_t face = 0;
            uint32_t corner = 0;
            uint32_t from = 0;
            uint32_t to = 0;
        };

        Surface readSurface(const std::span<const PackedVertex> vertices, const std::span<const uint32_t> indices,
            const Vector3& scale)
        {
            Surface surface;
            const Vec3d s{scale.getX(), scale.getY(), scale.getZ()};
            surface.points.reserve(vertices.size());
            surface.welds.reserve(vertices.size());
            std::unordered_map<PositionKey, uint32_t, PositionKeyHash> unique;
            unique.reserve(vertices.size());
            for (const PackedVertex& v : vertices) {
                const PositionKey key{{floatBits(v.px), floatBits(v.py), floatBits(v.pz)}};
                const auto [it, inserted] = unique.try_emplace(key, static_cast<uint32_t>(unique.size()));
                surface.welds.push_back(it->second);
                surface.points.push_back({v.px * s.x, v.py * s.y, v.pz * s.z});
            }

            const size_t cornerCount = indices.empty() ? vertices.size() : indices.size();
            const size_t faceCount = cornerCount / 3;
            surface.faces.resize(faceCount);
            std::vector<HalfEdge> edges;
            edges.reserve(faceCount * 3);
            for (size_t f = 0; f < faceCount; ++f) {
                Face& face = surface.faces[f];
                bool valid = true;
                for (size_t j = 0; j < 3; ++j) {
                    const uint32_t v = indices.empty() ? static_cast<uint32_t>(f * 3 + j) : indices[f * 3 + j];
                    valid = valid && v < vertices.size();
                    face.vertices[j] = valid ? v : 0;
                    face.welds[j] = valid ? surface.welds[v] : 0;
                }
                if (!valid) {
                    face.ignored = true;
                    continue;
                }
                const Vec3d& a = surface.points[face.vertices[0]];
                const Vec3d& b = surface.points[face.vertices[1]];
                const Vec3d& c = surface.points[face.vertices[2]];
                const Vec3d n = cross(b - a, c - a);
                face.area = length(n) * 0.5;
                face.normal = normalized(n);
                const double longest = std::max({dot(b - a, b - a), dot(c - b, c - b), dot(a - c, a - c)});
                // A sliver this thin has no stable plane in single precision.
                face.ignored = !(face.area > longest * 1e-6);
                if (face.ignored) {
                    continue;
                }
                for (uint32_t j = 0; j < 3; ++j) {
                    const uint32_t from = face.welds[j];
                    const uint32_t to = face.welds[(j + 1) % 3];
                    const uint64_t key = (static_cast<uint64_t>(std::min(from, to)) << 32) | std::max(from, to);
                    edges.push_back({key, static_cast<uint32_t>(f), j, from, to});
                }
            }

            std::sort(edges.begin(), edges.end(), [](const HalfEdge& a, const HalfEdge& b) {
                return a.key != b.key ? a.key < b.key : a.face != b.face ? a.face < b.face : a.corner < b.corner;
            });
            std::vector<uint8_t> used(edges.size(), 0);
            for (size_t begin = 0; begin < edges.size();) {
                size_t end = begin + 1;
                while (end < edges.size() && edges[end].key == edges[begin].key) {
                    ++end;
                }
                // Each half-edge joins the opposite one whose face turns least from its own, so the
                // two sides of a doubled shell (four faces on an edge) stay two surfaces.
                for (size_t i = begin; i < end; ++i) {
                    if (used[i]) {
                        continue;
                    }
                    size_t best = end;
                    double bestDot = -std::numeric_limits<double>::infinity();
                    for (size_t k = begin; k < end; ++k) {
                        if (k == i || used[k] || edges[k].from != edges[i].to || edges[k].to != edges[i].from) {
                            continue;
                        }
                        const double d = dot(surface.faces[edges[i].face].normal, surface.faces[edges[k].face].normal);
                        if (d > bestDot) {
                            bestDot = d;
                            best = k;
                        }
                    }
                    if (best != end) {
                        used[i] = used[best] = 1;
                        surface.faces[edges[i].face].neighbors[edges[i].corner] = static_cast<int32_t>(edges[best].face);
                        surface.faces[edges[best].face].neighbors[edges[best].corner] = static_cast<int32_t>(edges[i].face);
                    }
                }
                begin = end;
            }
            return surface;
        }

        // Flood fills from each unassigned face over neighbours within the stretch cone of the seed.
        std::vector<std::vector<uint32_t>> growCharts(const Surface& surface, const LightmapUnwrapOptions& options)
        {
            constexpr size_t kMaxChartFaces = 8192;
            const double cosine = 1.0 / std::max(static_cast<double>(options.maxStretch), 1.0);
            std::vector<uint8_t> assigned(surface.faces.size(), 0);
            std::vector<std::vector<uint32_t>> charts;
            for (uint32_t seed = 0; seed < surface.faces.size(); ++seed) {
                if (assigned[seed] || surface.faces[seed].ignored) {
                    continue;
                }
                std::vector<uint32_t> faces{seed};
                assigned[seed] = 1;
                const Vec3d& normal = surface.faces[seed].normal;
                for (size_t i = 0; i < faces.size() && faces.size() < kMaxChartFaces; ++i) {
                    for (const int32_t neighbor : surface.faces[faces[i]].neighbors) {
                        if (neighbor < 0 || assigned[neighbor] || dot(surface.faces[neighbor].normal, normal) < cosine) {
                            continue;
                        }
                        assigned[neighbor] = 1;
                        faces.push_back(static_cast<uint32_t>(neighbor));
                        if (faces.size() == kMaxChartFaces) {
                            break;
                        }
                    }
                }
                charts.push_back(std::move(faces));
            }
            return charts;
        }

        // Overlap of two triangles' interiors; a shared edge or corner is not one.
        bool trianglesOverlap(const std::array<Vec2d, 3>& a, const std::array<Vec2d, 3>& b, const double extent)
        {
            for (const auto* triangle : {&a, &b}) {
                for (size_t i = 0; i < 3; ++i) {
                    const Vec2d& p = (*triangle)[i];
                    const Vec2d& q = (*triangle)[(i + 1) % 3];
                    const Vec2d axis{-(q[1] - p[1]), q[0] - p[0]};
                    double minA = std::numeric_limits<double>::infinity();
                    double maxA = -minA;
                    double minB = minA;
                    double maxB = maxA;
                    for (size_t k = 0; k < 3; ++k) {
                        const double pa = a[k][0] * axis[0] + a[k][1] * axis[1];
                        const double pb = b[k][0] * axis[0] + b[k][1] * axis[1];
                        minA = std::min(minA, pa);
                        maxA = std::max(maxA, pa);
                        minB = std::min(minB, pb);
                        maxB = std::max(maxB, pb);
                    }
                    const double epsilon = 1e-10 * extent * std::hypot(axis[0], axis[1]);
                    if (maxA <= minB + epsilon || maxB <= minA + epsilon) {
                        return false;
                    }
                }
            }
            return true;
        }

        bool hasOverlap(const std::vector<Vec2d>& uv, const std::vector<Triangle>& triangles)
        {
            const size_t count = triangles.size();
            if (count < 2) {
                return false;
            }
            Vec2d lo{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
            Vec2d hi{-lo[0], -lo[1]};
            struct Box { Vec2d lo; Vec2d hi; };
            std::vector<Box> boxes(count);
            for (size_t t = 0; t < count; ++t) {
                Box& box = boxes[t];
                box.lo = box.hi = uv[triangles[t][0]];
                for (size_t k = 1; k < 3; ++k) {
                    for (size_t axis = 0; axis < 2; ++axis) {
                        box.lo[axis] = std::min(box.lo[axis], uv[triangles[t][k]][axis]);
                        box.hi[axis] = std::max(box.hi[axis], uv[triangles[t][k]][axis]);
                    }
                }
                for (size_t axis = 0; axis < 2; ++axis) {
                    lo[axis] = std::min(lo[axis], box.lo[axis]);
                    hi[axis] = std::max(hi[axis], box.hi[axis]);
                }
            }
            const double extent = std::max(hi[0] - lo[0], hi[1] - lo[1]);
            if (!(extent > 0.0)) {
                return false;
            }

            // A uniform grid of about one triangle per cell; a pair is tested in the one cell that
            // holds the low corner of its boxes' intersection.
            const int grid = std::clamp(static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count)))), 1, 1024);
            const auto cellOf = [&](const double value, const size_t axis) {
                const double span = hi[axis] - lo[axis];
                const int cell = span > 0.0 ? static_cast<int>((value - lo[axis]) / span * grid) : 0;
                return std::clamp(cell, 0, grid - 1);
            };
            std::vector<uint32_t> cellStart(static_cast<size_t>(grid) * grid + 1, 0);
            const auto forCells = [&](const Box& box, const auto& visit) {
                const int x0 = cellOf(box.lo[0], 0), x1 = cellOf(box.hi[0], 0);
                const int y0 = cellOf(box.lo[1], 1), y1 = cellOf(box.hi[1], 1);
                for (int y = y0; y <= y1; ++y) {
                    for (int x = x0; x <= x1; ++x) {
                        visit(static_cast<size_t>(y) * grid + x);
                    }
                }
            };
            for (const Box& box : boxes) {
                forCells(box, [&](const size_t cell) { ++cellStart[cell + 1]; });
            }
            for (size_t i = 1; i < cellStart.size(); ++i) {
                cellStart[i] += cellStart[i - 1];
            }
            std::vector<uint32_t> cellItems(cellStart.back());
            std::vector<uint32_t> cursor(cellStart.begin(), cellStart.end() - 1);
            for (uint32_t t = 0; t < count; ++t) {
                forCells(boxes[t], [&](const size_t cell) { cellItems[cursor[cell]++] = t; });
            }

            const auto corners = [&](const uint32_t t) {
                return std::array<Vec2d, 3>{uv[triangles[t][0]], uv[triangles[t][1]], uv[triangles[t][2]]};
            };
            for (size_t cell = 0; cell + 1 < cellStart.size(); ++cell) {
                for (uint32_t i = cellStart[cell]; i < cellStart[cell + 1]; ++i) {
                    const Box& a = boxes[cellItems[i]];
                    for (uint32_t k = i + 1; k < cellStart[cell + 1]; ++k) {
                        const Box& b = boxes[cellItems[k]];
                        if (a.hi[0] <= b.lo[0] || b.hi[0] <= a.lo[0] || a.hi[1] <= b.lo[1] || b.hi[1] <= a.lo[1]) {
                            continue;
                        }
                        const size_t home = static_cast<size_t>(cellOf(std::max(a.lo[1], b.lo[1]), 1)) * grid +
                            cellOf(std::max(a.lo[0], b.lo[0]), 0);
                        if (home == cell && trianglesOverlap(corners(cellItems[i]), corners(cellItems[k]), extent)) {
                            return true;
                        }
                    }
                }
            }
            return false;
        }

        // The chart's area in the plane, or nothing when a triangle is flipped, stretched or scaled
        // past the limits, or two overlap.
        std::optional<double> checkChart(const std::vector<Vec3d>& positions, const std::vector<Triangle>& triangles,
            const std::vector<Vec2d>& uv, const double worldArea, const LightmapUnwrapOptions& options)
        {
            double area = 0.0;
            double minRatio = std::numeric_limits<double>::infinity();
            double maxRatio = 0.0;
            for (const Triangle& t : triangles) {
                // The triangle in its own plane: a at the origin, b on the x axis.
                const Vec3d e1 = positions[t[1]] - positions[t[0]];
                const Vec3d e2 = positions[t[2]] - positions[t[0]];
                const double len = length(e1);
                const double doubleArea = length(cross(e1, e2));
                if (!(len > 0.0) || !(doubleArea > 0.0)) {
                    return std::nullopt;
                }
                const double x = dot(e2, e1) / len;
                const double y = doubleArea / len;
                const Vec2d& p = uv[t[0]];
                const Vec2d& q = uv[t[1]];
                const Vec2d& r = uv[t[2]];
                const double determinant = cross2(p, q, r);
                if (!(determinant > 0.0)) {
                    return std::nullopt;
                }
                area += determinant * 0.5;
                // Columns of the plane-to-atlas Jacobian; its larger squared singular value over
                // its determinant is the ratio of the two stretches.
                const double ux = (q[0] - p[0]) / len;
                const double vx = (q[1] - p[1]) / len;
                const double uy = (r[0] - p[0] - ux * x) / y;
                const double vy = (r[1] - p[1] - vx * x) / y;
                const double aa = ux * ux + vx * vx;
                const double bb = uy * uy + vy * vy;
                const double cc = ux * uy + vx * vy;
                const double largest = (aa + bb + std::sqrt((aa - bb) * (aa - bb) + 4.0 * cc * cc)) * 0.5;
                const double ratio = determinant / doubleArea;
                const double stretch = largest / ratio;
                if (!std::isfinite(stretch) || stretch > options.maxStretch * (1.0 + 1e-8)) {
                    return std::nullopt;
                }
                minRatio = std::min(minRatio, ratio);
                maxRatio = std::max(maxRatio, ratio);
            }
            const double mean = area / worldArea;
            const double limit = std::max(static_cast<double>(options.maxAreaRatio), 1.0);
            if (minRatio / mean < 1.0 / limit - 1e-8 || maxRatio / mean > limit + 1e-8) {
                return std::nullopt;
            }
            if (hasOverlap(uv, triangles)) {
                return std::nullopt;
            }
            return area;
        }

        struct Bounds { Vec2d lo; Vec2d hi; };

        Bounds boundsOf(const std::vector<Vec2d>& points)
        {
            Bounds b{points.front(), points.front()};
            for (const Vec2d& p : points) {
                for (size_t axis = 0; axis < 2; ++axis) {
                    b.lo[axis] = std::min(b.lo[axis], p[axis]);
                    b.hi[axis] = std::max(b.hi[axis], p[axis]);
                }
            }
            return b;
        }

        // Turns the chart onto its principal axes when that shrinks its rectangle.
        void alignChart(std::vector<Vec2d>& uv)
        {
            double mx = 0.0, my = 0.0;
            for (const Vec2d& p : uv) {
                mx += p[0];
                my += p[1];
            }
            mx /= static_cast<double>(uv.size());
            my /= static_cast<double>(uv.size());
            double xx = 0.0, yy = 0.0, xy = 0.0;
            for (const Vec2d& p : uv) {
                xx += (p[0] - mx) * (p[0] - mx);
                yy += (p[1] - my) * (p[1] - my);
                xy += (p[0] - mx) * (p[1] - my);
            }
            const double angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
            const double c = std::cos(angle);
            const double s = std::sin(angle);
            std::vector<Vec2d> rotated(uv.size());
            for (size_t i = 0; i < uv.size(); ++i) {
                rotated[i] = {c * uv[i][0] + s * uv[i][1], -s * uv[i][0] + c * uv[i][1]};
            }
            const Bounds a = boundsOf(uv);
            const Bounds b = boundsOf(rotated);
            if ((b.hi[0] - b.lo[0]) * (b.hi[1] - b.lo[1]) < (a.hi[0] - a.lo[0]) * (a.hi[1] - a.lo[1])) {
                uv = std::move(rotated);
            }
        }

        std::vector<std::vector<uint32_t>> connectedComponents(const Surface& surface, const std::span<const uint32_t> faces,
            std::vector<int32_t>& mark)
        {
            // `mark` is all -1 outside this call.
            for (const uint32_t f : faces) {
                mark[f] = 0;
            }
            std::vector<std::vector<uint32_t>> components;
            for (const uint32_t seed : faces) {
                if (mark[seed] != 0) {
                    continue;
                }
                std::vector<uint32_t> component{seed};
                mark[seed] = 1;
                for (size_t i = 0; i < component.size(); ++i) {
                    for (const int32_t neighbor : surface.faces[component[i]].neighbors) {
                        if (neighbor >= 0 && mark[neighbor] == 0) {
                            mark[neighbor] = 1;
                            component.push_back(static_cast<uint32_t>(neighbor));
                        }
                    }
                }
                components.push_back(std::move(component));
            }
            for (const uint32_t f : faces) {
                mark[f] = -1;
            }
            return components;
        }

        // Projects the faces onto their mean plane; a projection that fails the checks is halved
        // (in growth order, so each half is compact) until its pieces pass.
        void parameterize(Surface& surface, const std::span<const uint32_t> faces, const LightmapUnwrapOptions& options,
            std::vector<ChartData>& charts, std::vector<int32_t>& mark)
        {
            Vec3d normal;
            for (const uint32_t f : faces) {
                normal = normal + surface.faces[f].normal * surface.faces[f].area;
            }
            normal = normalized(normal);
            const Vec3d axis = std::abs(normal.x) < 0.8 ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0};
            const Vec3d u = normalized(cross(axis, normal));
            const Vec3d v = cross(normal, u);

            ChartData chart;
            chart.faces.assign(faces.begin(), faces.end());
            chart.triangles.reserve(faces.size());
            std::vector<Vec3d> positions;
            const Vec3d origin = surface.points[surface.faces[faces.front()].vertices[0]];
            double worldArea = 0.0;
            for (const uint32_t f : faces) {
                const Face& face = surface.faces[f];
                worldArea += face.area;
                Triangle triangle{};
                for (size_t j = 0; j < 3; ++j) {
                    const auto [it, inserted] = chart.local.try_emplace(face.welds[j], static_cast<uint32_t>(positions.size()));
                    if (inserted) {
                        const Vec3d p = surface.points[face.vertices[j]] - origin;
                        positions.push_back(p);
                        chart.uv.push_back({dot(p, u), dot(p, v)});
                    }
                    triangle[j] = it->second;
                }
                chart.triangles.push_back(triangle);
            }

            const std::optional<double> area = checkChart(positions, chart.triangles, chart.uv, worldArea, options);
            if (!area) {
                if (faces.size() == 1) {
                    surface.faces[faces.front()].ignored = true;
                    return;
                }
                const size_t half = faces.size() / 2;
                for (const std::span<const uint32_t> part : {faces.first(half), faces.subspan(half)}) {
                    for (const std::vector<uint32_t>& component : connectedComponents(surface, part, mark)) {
                        parameterize(surface, component, options, charts, mark);
                    }
                }
                return;
            }

            // The projection shrinks whatever leans from the plane: restore the chart's area.
            const double scale = std::sqrt(worldArea / *area);
            for (Vec2d& p : chart.uv) {
                p[0] *= scale;
                p[1] *= scale;
            }
            alignChart(chart.uv);
            const Bounds bounds = boundsOf(chart.uv);
            for (Vec2d& p : chart.uv) {
                p[0] -= bounds.lo[0];
                p[1] -= bounds.lo[1];
            }
            chart.width = bounds.hi[0] - bounds.lo[0];
            chart.height = bounds.hi[1] - bounds.lo[1];
            charts.push_back(std::move(chart));
        }

        // Shelves across the atlas, tallest charts first; false when they do not fit.
        bool packCharts(std::vector<ChartData>& charts, const std::vector<uint32_t>& order, const double density,
            const double border, const int resolution, const double minTexels)
        {
            struct Shelf { int x = 0; int y = 0; int height = 0; };
            std::vector<Shelf> shelves;
            int used = 0;
            for (const uint32_t index : order) {
                ChartData& chart = charts[index];
                const auto axisDensity = [&](const double extent) {
                    return extent > 0.0 && extent * density < minTexels ? minTexels / extent : density;
                };
                chart.densityX = axisDensity(chart.width);
                chart.densityY = axisDensity(chart.height);
                const double w = std::ceil(chart.width * chart.densityX + border * 2.0);
                const double h = std::ceil(chart.height * chart.densityY + border * 2.0);
                if (!(w <= resolution) || !(h <= resolution)) {
                    return false;
                }
                const int width = std::max(1, static_cast<int>(w));
                const int height = std::max(1, static_cast<int>(h));
                Shelf* best = nullptr;
                for (Shelf& shelf : shelves) {
                    if (shelf.height >= height && shelf.x + width <= resolution && (!best || shelf.x > best->x)) {
                        best = &shelf;
                    }
                }
                if (!best) {
                    if (used + height > resolution) {
                        return false;
                    }
                    shelves.push_back({0, used, height});
                    used += height;
                    best = &shelves.back();
                }
                chart.cell = {best->x, best->y, width, height};
                best->x += width;
            }
            return true;
        }
    }

    std::optional<LightmapUnwrap> unwrapLightmapUvs(const std::span<const PackedVertex> vertices,
        const std::span<const uint32_t> indices, const LightmapUnwrapOptions& options)
    {
        const int resolution = options.resolution;
        const int padding = options.padding;
        if (resolution < 4 || padding < 0 || 2 * padding + 1 >= resolution) {
            return std::nullopt;
        }

        Surface surface = readSurface(vertices, indices, options.scale);
        std::vector<ChartData> charts;
        std::vector<int32_t> mark(surface.faces.size(), -1);
        for (const std::vector<uint32_t>& faces : growCharts(surface, options)) {
            parameterize(surface, faces, options, charts, mark);
        }

        LightmapUnwrap result;
        // Half a texel past the gutter keeps a chart's edge off the centres of the gutter's texels.
        const double border = padding + 0.5;
        const double minTexels = std::max(static_cast<double>(options.minChartTexels), 0.0);
        double density = 0.0;
        if (!charts.empty()) {
            std::vector<uint32_t> order(charts.size());
            for (uint32_t i = 0; i < order.size(); ++i) {
                order[i] = i;
            }
            std::stable_sort(order.begin(), order.end(), [&](const uint32_t a, const uint32_t b) {
                return charts[a].height != charts[b].height ? charts[a].height > charts[b].height
                                                            : charts[a].width > charts[b].width;
            });
            if (options.texelsPerUnit > 0.0f && packCharts(charts, order, options.texelsPerUnit, border, resolution, minTexels)) {
                density = options.texelsPerUnit;
            } else {
                double area = 0.0;
                for (const ChartData& chart : charts) {
                    area += chart.width * chart.height;
                }
                double low = 0.0;
                double high = area > 0.0 ? resolution / std::sqrt(area) : 1.0;
                bool packed = false;
                for (int iteration = 0; iteration < 24; ++iteration) {
                    const double middle = (low + high) * 0.5;
                    if (packCharts(charts, order, middle, border, resolution, minTexels)) {
                        low = middle;
                        packed = true;
                    } else {
                        high = middle;
                    }
                }
                // The last trial may have failed and left cells of a density that does not fit.
                if (!packed || !packCharts(charts, order, low, border, resolution, minTexels)) {
                    return std::nullopt;
                }
                density = low;
                result.fitted = true;
            }
        }
        result.texelsPerUnit = static_cast<float>(density);

        const size_t faceCount = surface.faces.size();
        result.faceChart.assign(faceCount, -1);
        result.charts.reserve(charts.size());
        // Per face its corners' atlas UVs, as the single-precision values the GPU gets.
        std::vector<std::array<std::array<float, 2>, 3>> faceUv(faceCount);
        struct WeldUv { float u = 0.0f; float v = 0.0f; bool set = false; };
        std::vector<WeldUv> weldUv(vertices.size());
        for (size_t c = 0; c < charts.size(); ++c) {
            const ChartData& chart = charts[c];
            result.charts.push_back(chart.cell);
            for (size_t i = 0; i < chart.faces.size(); ++i) {
                const uint32_t f = chart.faces[i];
                std::array<Vec2d, 3> rounded{};
                for (size_t j = 0; j < 3; ++j) {
                    const Vec2d& p = chart.uv[chart.triangles[i][j]];
                    const auto atlas = [&](const double value, const int cell, const double axisDensity) {
                        return static_cast<float>((cell + border + value * axisDensity) / resolution);
                    };
                    faceUv[f][j] = {atlas(p[0], chart.cell.x, chart.densityX), atlas(p[1], chart.cell.y, chart.densityY)};
                    rounded[j] = {faceUv[f][j][0], faceUv[f][j][1]};
                }
                // A triangle that rounding collapsed or flipped would be baked from behind.
                if (cross2(rounded[0], rounded[1], rounded[2]) > 0.0) {
                    result.faceChart[f] = static_cast<int32_t>(c);
                    for (size_t j = 0; j < 3; ++j) {
                        WeldUv& w = weldUv[surface.faces[f].welds[j]];
                        if (!w.set) {
                            w = {faceUv[f][j][0], faceUv[f][j][1], true};
                        }
                    }
                }
            }
        }

        result.indices.reserve(faceCount * 3);
        result.vertices.reserve(vertices.size() + vertices.size() / 4);
        std::unordered_map<uint64_t, uint32_t> emitted;
        emitted.reserve(vertices.size() * 2);
        const auto emit = [&](const uint32_t source, const float u, const float v) {
            PackedVertex vertex = vertices[source];
            vertex.u1 = u;
            vertex.v1 = v;
            result.vertices.push_back(vertex);
            result.sourceVertex.push_back(source);
            return static_cast<uint32_t>(result.vertices.size() - 1);
        };
        for (size_t f = 0; f < faceCount; ++f) {
            const Face& face = surface.faces[f];
            const int32_t chart = result.faceChart[f];
            if (chart >= 0) {
                for (size_t j = 0; j < 3; ++j) {
                    // One weld has one UV in a chart, so the source vertex and chart identify it.
                    const uint64_t key = (static_cast<uint64_t>(face.vertices[j]) << 32) | static_cast<uint32_t>(chart);
                    const auto [it, inserted] = emitted.try_emplace(key, 0);
                    if (inserted) {
                        it->second = emit(face.vertices[j], faceUv[f][j][0], faceUv[f][j][1]);
                    }
                    result.indices.push_back(it->second);
                }
                continue;
            }
            ++result.excludedFaces;
            WeldUv uv;
            for (size_t j = 0; j < 3 && !uv.set; ++j) {
                if (face.welds[j] < weldUv.size() && weldUv[face.welds[j]].set) {
                    uv = weldUv[face.welds[j]];
                }
            }
            for (size_t j = 0; j < 3; ++j) {
                result.indices.push_back(emit(face.vertices[j], uv.u, uv.v));
            }
        }
        return result;
    }

    namespace
    {
        // Where a vertex colour follows the packed vertex: its type and the stride.
        struct PackedColorLayout
        {
            bool hasColor = false;
            bool bytes = false;
            size_t stride = sizeof(PackedVertex);
        };

        std::optional<PackedColorLayout> packedColorLayout(const VertexFormat& format, const bool allowColor)
        {
            if (formatIsPackedVertexLayout(format)) {
                return PackedColorLayout{};
            }
            if (!allowColor || !format.isInterleaved() || format.isInstancing()) {
                return std::nullopt;
            }
            const auto standard = VertexFormat::standardElements();
            const auto& elements = format.elements();
            if (elements.size() != standard.size() + 1) {
                return std::nullopt;
            }
            for (size_t i = 0; i < standard.size(); ++i) {
                const VertexElement& a = elements[i];
                const VertexElement& b = standard[i];
                if (a.semantic != b.semantic || a.dataType != b.dataType || a.componentCount != b.componentCount ||
                    a.offset != b.offset || a.normalized != b.normalized) {
                    return std::nullopt;
                }
            }
            const VertexElement& color = elements.back();
            if (color.semantic != VertexSemantic::SEMANTIC_COLOR || color.componentCount != 4 ||
                color.offset != sizeof(PackedVertex)) {
                return std::nullopt;
            }
            const size_t stride = static_cast<size_t>(format.size());
            if (color.dataType == VertexDataType::TYPE_FLOAT32 && stride >= sizeof(PackedVertex) + 16) {
                return PackedColorLayout{true, false, stride};
            }
            if (color.dataType == VertexDataType::TYPE_UINT8 && color.normalized && stride >= sizeof(PackedVertex) + 4) {
                return PackedColorLayout{true, true, stride};
            }
            return std::nullopt;
        }

        bool readTriangles(const Mesh& mesh, std::vector<PackedVertex>& vertices, std::vector<uint32_t>& indices,
            std::vector<std::array<float, 4>>* colors)
        {
            const auto vertexBuffer = mesh.getVertexBuffer();
            const auto indexBuffer = mesh.getIndexBuffer();
            const Primitive primitive = mesh.getPrimitive();
            if (!vertexBuffer || !vertexBuffer->format() ||
                primitive.type != PrimitiveType::PRIMITIVE_TRIANGLES || primitive.base < 0 || primitive.count < 3) {
                return false;
            }
            const auto layout = packedColorLayout(*vertexBuffer->format(), colors != nullptr);
            if (!layout) {
                return false;
            }
            const auto& bytes = vertexBuffer->storage();
            const size_t vertexCount = static_cast<size_t>(std::max(vertexBuffer->numVertices(), 0));
            if (vertexCount == 0 || bytes.size() != vertexCount * layout->stride) {
                return false;
            }
            vertices.resize(vertexCount);
            if (colors) {
                colors->clear();
                if (layout->hasColor) {
                    colors->resize(vertexCount);
                }
            }
            for (size_t i = 0; i < vertexCount; ++i) {
                const uint8_t* vertex = bytes.data() + i * layout->stride;
                std::memcpy(&vertices[i], vertex, sizeof(PackedVertex));
                if (!layout->hasColor) {
                    continue;
                }
                auto& color = (*colors)[i];
                if (layout->bytes) {
                    for (size_t k = 0; k < 4; ++k) {
                        color[k] = static_cast<float>(vertex[sizeof(PackedVertex) + k]) / 255.0f;
                    }
                } else {
                    std::memcpy(color.data(), vertex + sizeof(PackedVertex), sizeof(color));
                }
            }

            const size_t first = static_cast<size_t>(primitive.base);
            const size_t count = static_cast<size_t>(primitive.count) / 3 * 3;
            indices.resize(count);
            if (primitive.indexed && indexBuffer) {
                const auto& indexBytes = indexBuffer->storage();
                const size_t size = static_cast<size_t>(indexFormatBytes(indexBuffer->format()));
                if ((first + count) * size > indexBytes.size()) {
                    return false;
                }
                for (size_t i = 0; i < count; ++i) {
                    uint32_t value = 0;
                    std::memcpy(&value, indexBytes.data() + (first + i) * size, size);   // little-endian
                    indices[i] = value + static_cast<uint32_t>(primitive.baseVertex);
                }
            } else {
                for (size_t i = 0; i < count; ++i) {
                    indices[i] = static_cast<uint32_t>(first + i);
                }
            }
            return true;
        }
    }

    bool readPackedTriangles(const Mesh& mesh, std::vector<PackedVertex>& vertices, std::vector<uint32_t>& indices)
    {
        return readTriangles(mesh, vertices, indices, nullptr);
    }

    bool readPackedTrianglesAndColors(const Mesh& mesh, std::vector<PackedVertex>& vertices,
        std::vector<uint32_t>& indices, std::vector<std::array<float, 4>>& colors)
    {
        return readTriangles(mesh, vertices, indices, &colors);
    }

    std::shared_ptr<Mesh> unwrapLightmapMesh(GraphicsDevice& device, const Mesh& mesh,
        const LightmapUnwrapOptions& options, LightmapUnwrap* unwrap)
    {
        std::vector<PackedVertex> vertices;
        std::vector<uint32_t> indices;
        if (!readPackedTriangles(mesh, vertices, indices)) {
            return nullptr;
        }

        std::optional<LightmapUnwrap> result = unwrapLightmapUvs(vertices, indices, options);
        if (!result) {
            return nullptr;
        }
        Vector3 lo(vertices[0].px, vertices[0].py, vertices[0].pz);
        Vector3 hi = lo;
        for (const PackedVertex& v : result->vertices) {
            lo = Vector3(std::min(lo.getX(), v.px), std::min(lo.getY(), v.py), std::min(lo.getZ(), v.pz));
            hi = Vector3(std::max(hi.getX(), v.px), std::max(hi.getY(), v.py), std::max(hi.getZ(), v.pz));
        }
        auto unwrapped = createPackedMesh(device, mesh.getVertexBuffer()->format(), result->vertices, result->indices, lo, hi);
        if (unwrap) {
            *unwrap = std::move(*result);
        }
        return unwrapped;
    }

    int unwrapRenderLightmapUvs(GraphicsDevice& device, RenderComponent& render, const LightmapUnwrapOptions& options)
    {
        Entity* entity = render.entity();
        if (!entity) {
            return 0;
        }
        int replaced = 0;
        // A copy: replacing instances changes the component's list.
        const std::vector<MeshInstance*> instances = render.meshInstances();
        // Instances of one mesh under one scale share the unwrapped copy.
        std::vector<std::tuple<const Mesh*, Vector3, std::shared_ptr<Mesh>>> done;
        for (MeshInstance* source : instances) {
            if (!source || !source->mesh() || source->skinInstance() || source->morphInstance() ||
                source->instancingCount() > 0) {
                continue;
            }
            GraphNode* node = source->node() ? source->node() : entity;
            const Vector3 scale = node->worldTransform().getScale();
            LightmapUnwrapOptions scaled = options;
            scaled.scale = Vector3(std::abs(scale.getX()), std::abs(scale.getY()), std::abs(scale.getZ()));

            std::shared_ptr<Mesh> mesh;
            for (const auto& [doneMesh, doneScale, unwrapped] : done) {
                if (doneMesh == source->mesh() && doneScale.getX() == scaled.scale.getX() &&
                    doneScale.getY() == scaled.scale.getY() && doneScale.getZ() == scaled.scale.getZ()) {
                    mesh = unwrapped;
                }
            }
            if (!mesh) {
                mesh = unwrapLightmapMesh(device, *source->mesh(), scaled);
                done.emplace_back(source->mesh(), scaled.scale, mesh);
            }
            if (!mesh) {
                continue;
            }
            auto instance = source->cloneWithMesh(node, mesh);
            if (!instance) {
                continue;
            }
            const auto clipping = source->clipping();
            const auto style = source->renderStyle();
            if (MeshInstance* added = render.addMeshInstance(std::move(instance))) {
                // The component would give a new instance ITS clipping and style; the copy keeps its source's.
                added->setClipping(clipping);
                added->setRenderStyle(style);
                render.removeMeshInstance(source);
                ++replaced;
            }
        }
        return replaced;
    }
}

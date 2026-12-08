// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.12.2026
//
// The lightmap unwrap (lightmapUnwrap.h), held to what a bake needs of an atlas: every chart in
// its own cell with the gutter around it, no two triangles of a chart over the same texels, none
// flipped, stretch and density within the limits, and the source mesh otherwise unchanged. The
// overlap and stretch oracles here are written independently of the unwrapper's own checks.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "framework/lightmapper/lightmapUnwrap.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/mesh.h"
#include "support/check.h"
#include "support/stubDevice.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    struct Soup
    {
        std::vector<PackedVertex> vertices;
        std::vector<uint32_t> indices;
    };

    using P2 = std::array<double, 2>;
    using P3 = std::array<double, 3>;

    PackedVertex vertex(const double x, const double y, const double z, const double nx, const double ny, const double nz)
    {
        PackedVertex v{};
        v.px = static_cast<float>(x);
        v.py = static_cast<float>(y);
        v.pz = static_cast<float>(z);
        v.nx = static_cast<float>(nx);
        v.ny = static_cast<float>(ny);
        v.nz = static_cast<float>(nz);
        v.tw = 1.0f;
        v.u1 = -7.0f;   // a value no unwrap writes
        v.v1 = -7.0f;
        return v;
    }

    /// 24 vertices, a normal per face, outward winding.
    Soup makeCube(const double size)
    {
        Soup soup;
        const double h = size * 0.5;
        for (int axis = 0; axis < 3; ++axis) {
            for (int side = -1; side <= 1; side += 2) {
                P3 n{0.0, 0.0, 0.0};
                n[axis] = side;
                const int a1 = (axis + 1) % 3;
                const int a2 = (axis + 2) % 3;
                const uint32_t base = static_cast<uint32_t>(soup.vertices.size());
                for (const auto& [s1, s2] : {std::pair{-1, -1}, std::pair{1, -1}, std::pair{1, 1}, std::pair{-1, 1}}) {
                    P3 p{};
                    p[axis] = side * h;
                    p[a1] = s1 * h;
                    p[a2] = s2 * h;
                    soup.vertices.push_back(vertex(p[0], p[1], p[2], n[0], n[1], n[2]));
                }
                // (a1, a2, axis) is right-handed, so the quad is counter-clockwise seen from +axis.
                if (side > 0) {
                    soup.indices.insert(soup.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
                } else {
                    soup.indices.insert(soup.indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
                }
            }
        }
        return soup;
    }

    /// A latitude-longitude sphere over shared vertices, so it is one connected surface.
    Soup makeSphere(const int rings, const int segments, const double radius)
    {
        Soup soup;
        const double pi = 3.14159265358979323846;
        soup.vertices.push_back(vertex(0.0, radius, 0.0, 0.0, 1.0, 0.0));
        for (int r = 1; r < rings; ++r) {
            const double phi = pi * r / rings;
            for (int s = 0; s < segments; ++s) {
                const double theta = 2.0 * pi * s / segments;
                const P3 n{std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta)};
                soup.vertices.push_back(vertex(n[0] * radius, n[1] * radius, n[2] * radius, n[0], n[1], n[2]));
            }
        }
        soup.vertices.push_back(vertex(0.0, -radius, 0.0, 0.0, -1.0, 0.0));
        const uint32_t south = static_cast<uint32_t>(soup.vertices.size() - 1);
        const auto at = [&](const int r, const int s) {
            return static_cast<uint32_t>(1 + (r - 1) * segments + (s % segments));
        };
        for (int s = 0; s < segments; ++s) {
            soup.indices.insert(soup.indices.end(), {0u, at(1, s + 1), at(1, s)});
            soup.indices.insert(soup.indices.end(), {south, at(rings - 1, s), at(rings - 1, s + 1)});
        }
        for (int r = 1; r + 1 < rings; ++r) {
            for (int s = 0; s < segments; ++s) {
                soup.indices.insert(soup.indices.end(), {at(r, s), at(r, s + 1), at(r + 1, s)});
                soup.indices.insert(soup.indices.end(), {at(r, s + 1), at(r + 1, s + 1), at(r + 1, s)});
            }
        }
        return soup;
    }

    /// A ramp winding three times round the y axis, rising slowly: every face looks up, and the
    /// turns lie over each other seen from above.
    Soup makeHelix()
    {
        Soup soup;
        const double pi = 3.14159265358979323846;
        const int steps = 72;
        for (int i = 0; i <= steps; ++i) {
            const double angle = 6.0 * pi * i / steps;
            const double y = 0.3 * i / steps;
            for (const double radius : {1.0, 2.0}) {
                soup.vertices.push_back(vertex(radius * std::cos(angle), y, radius * std::sin(angle), 0.0, 1.0, 0.0));
            }
        }
        for (uint32_t i = 0; i < static_cast<uint32_t>(steps); ++i) {
            const uint32_t a = i * 2;
            // Wound so the geometric normal points up.
            soup.indices.insert(soup.indices.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
        }
        return soup;
    }

    double cross2(const P2& a, const P2& b, const P2& c)
    {
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    }

    bool properCrossing(const P2& a, const P2& b, const P2& c, const P2& d, const double eps)
    {
        const double d1 = cross2(a, b, c);
        const double d2 = cross2(a, b, d);
        const double d3 = cross2(c, d, a);
        const double d4 = cross2(c, d, b);
        return ((d1 > eps && d2 < -eps) || (d1 < -eps && d2 > eps)) && ((d3 > eps && d4 < -eps) || (d3 < -eps && d4 > eps));
    }

    bool strictlyInside(const P2& p, const std::array<P2, 3>& t, const double eps)
    {
        return cross2(t[0], t[1], p) > eps && cross2(t[1], t[2], p) > eps && cross2(t[2], t[0], p) > eps;
    }

    /// Interiors overlap: two edges cross properly, or one's centroid is inside the other.
    bool overlap(const std::array<P2, 3>& a, const std::array<P2, 3>& b, const double eps)
    {
        for (int i = 0; i < 3; ++i) {
            for (int k = 0; k < 3; ++k) {
                if (properCrossing(a[i], a[(i + 1) % 3], b[k], b[(k + 1) % 3], eps)) {
                    return true;
                }
            }
        }
        const auto centroid = [](const std::array<P2, 3>& t) {
            return P2{(t[0][0] + t[1][0] + t[2][0]) / 3.0, (t[0][1] + t[1][1] + t[2][1]) / 3.0};
        };
        return strictlyInside(centroid(a), b, eps) || strictlyInside(centroid(b), a, eps);
    }

    P3 position(const PackedVertex& v, const Vector3& scale)
    {
        return {static_cast<double>(v.px) * scale.getX(), static_cast<double>(v.py) * scale.getY(),
            static_cast<double>(v.pz) * scale.getZ()};
    }

    P3 sub(const P3& a, const P3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
    double dot(const P3& a, const P3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

    double worldArea(const P3& a, const P3& b, const P3& c)
    {
        const P3 e1 = sub(b, a);
        const P3 e2 = sub(c, a);
        return 0.5 * std::sqrt(std::max(0.0, dot(e1, e1) * dot(e2, e2) - dot(e1, e2) * dot(e1, e2)));
    }

    /// Ratio of the longest to the shortest stretch of a triangle's map into the atlas, from the
    /// first fundamental form of the surface over its UVs.
    double stretchOf(const P3& a, const P3& b, const P3& c, const P2& ua, const P2& ub, const P2& uc)
    {
        const P3 e1 = sub(b, a);
        const P3 e2 = sub(c, a);
        const double d11 = ub[0] - ua[0], d12 = uc[0] - ua[0];
        const double d21 = ub[1] - ua[1], d22 = uc[1] - ua[1];
        const double det = d11 * d22 - d12 * d21;
        // Surface derivatives along u and v.
        const P3 su{(e1[0] * d22 - e2[0] * d21) / det, (e1[1] * d22 - e2[1] * d21) / det, (e1[2] * d22 - e2[2] * d21) / det};
        const P3 sv{(e2[0] * d11 - e1[0] * d12) / det, (e2[1] * d11 - e1[1] * d12) / det, (e2[2] * d11 - e1[2] * d12) / det};
        const double e = dot(su, su), f = dot(su, sv), g = dot(sv, sv);
        const double root = std::sqrt((e - g) * (e - g) + 4.0 * f * f);
        return std::sqrt((e + g + root) / (e + g - root));
    }

    struct Summary
    {
        double worstStretch = 1.0;
        double coveredTexels = 0.0;
    };

    /// Every property a bake relies on; returns what the callers assert numbers of.
    Summary validate(const std::string& name, const Soup& source, const LightmapUnwrap& unwrap,
        const LightmapUnwrapOptions& options)
    {
        Summary summary;
        const size_t corners = source.indices.empty() ? source.vertices.size() / 3 * 3 : source.indices.size();
        const size_t faces = corners / 3;
        check(unwrap.indices.size() == corners && unwrap.faceChart.size() == faces, name + ": triangles kept in number");
        check(unwrap.sourceVertex.size() == unwrap.vertices.size(), name + ": a source for every vertex");
        if (failureCount() > 0 && (unwrap.indices.size() != corners || unwrap.faceChart.size() != faces)) {
            return summary;
        }

        bool sameMesh = true;
        for (size_t i = 0; i < corners; ++i) {
            const uint32_t expected = source.indices.empty() ? static_cast<uint32_t>(i) : source.indices[i];
            const uint32_t out = unwrap.indices[i];
            sameMesh = sameMesh && out < unwrap.vertices.size() && unwrap.sourceVertex[out] == expected;
            if (sameMesh) {
                PackedVertex a = unwrap.vertices[out];
                PackedVertex b = source.vertices[expected];
                a.u1 = a.v1 = b.u1 = b.v1 = 0.0f;
                sameMesh = std::memcmp(&a, &b, sizeof(PackedVertex)) == 0;
            }
        }
        check(sameMesh, name + ": each corner copies its source vertex, UV1 apart");

        const double res = options.resolution;
        const double border = options.padding + 0.5;
        bool cellsInside = true;
        bool cellsDisjoint = true;
        for (size_t i = 0; i < unwrap.charts.size(); ++i) {
            const auto& a = unwrap.charts[i];
            cellsInside = cellsInside && a.x >= 0 && a.y >= 0 && a.width > 0 && a.height > 0 &&
                a.x + a.width <= options.resolution && a.y + a.height <= options.resolution;
            for (size_t k = i + 1; k < unwrap.charts.size(); ++k) {
                const auto& b = unwrap.charts[k];
                cellsDisjoint = cellsDisjoint &&
                    (a.x + a.width <= b.x || b.x + b.width <= a.x || a.y + a.height <= b.y || b.y + b.height <= a.y);
            }
        }
        check(cellsInside, name + ": chart cells inside the atlas");
        check(cellsDisjoint, name + ": chart cells do not overlap");

        std::vector<std::vector<std::array<P2, 3>>> chartTriangles(unwrap.charts.size());
        // Within a chart one position has one UV.
        std::map<std::tuple<int32_t, float, float, float>, std::array<float, 2>> uvAt;
        bool insideCell = true;
        bool unflipped = true;
        bool continuous = true;
        bool collapsed = true;
        int excluded = 0;
        for (size_t f = 0; f < faces; ++f) {
            const int32_t chart = unwrap.faceChart[f];
            std::array<P2, 3> uv{};
            std::array<P3, 3> p{};
            for (size_t j = 0; j < 3; ++j) {
                const PackedVertex& v = unwrap.vertices[unwrap.indices[f * 3 + j]];
                uv[j] = {v.u1 * res, v.v1 * res};
                p[j] = position(v, options.scale);
            }
            if (chart < 0) {
                ++excluded;
                collapsed = collapsed && uv[0] == uv[1] && uv[1] == uv[2];
                continue;
            }
            if (static_cast<size_t>(chart) >= unwrap.charts.size()) {
                insideCell = false;
                continue;
            }
            const auto& cell = unwrap.charts[chart];
            for (size_t j = 0; j < 3; ++j) {
                insideCell = insideCell && uv[j][0] >= cell.x + border - 1e-3 && uv[j][0] <= cell.x + cell.width - border + 1e-3 &&
                    uv[j][1] >= cell.y + border - 1e-3 && uv[j][1] <= cell.y + cell.height - border + 1e-3;
                const PackedVertex& v = unwrap.vertices[unwrap.indices[f * 3 + j]];
                const auto [it, inserted] = uvAt.try_emplace({chart, v.px, v.py, v.pz}, std::array<float, 2>{v.u1, v.v1});
                continuous = continuous && it->second == std::array<float, 2>{v.u1, v.v1};
            }
            const double area = 0.5 * cross2(uv[0], uv[1], uv[2]);
            unflipped = unflipped && area > 0.0;
            summary.coveredTexels += area;
            summary.worstStretch = std::max(summary.worstStretch, stretchOf(p[0], p[1], p[2], uv[0], uv[1], uv[2]));
            chartTriangles[chart].push_back(uv);
        }
        check(insideCell, name + ": every charted corner inside its cell, the gutter clear");
        check(unflipped, name + ": no charted triangle flipped or empty");
        check(continuous, name + ": one UV per position within a chart");
        check(collapsed, name + ": an excluded triangle has one UV");
        check(excluded == unwrap.excludedFaces, name + ": excluded triangles counted");
        check(summary.worstStretch <= options.maxStretch * 1.01, name + ": stretch within the limit");

        bool noOverlap = true;
        for (const auto& triangles : chartTriangles) {
            for (size_t i = 0; i < triangles.size() && noOverlap; ++i) {
                for (size_t k = i + 1; k < triangles.size() && noOverlap; ++k) {
                    noOverlap = !overlap(triangles[i], triangles[k], 1e-6);
                }
            }
        }
        check(noOverlap, name + ": no two triangles of a chart overlap");
        return summary;
    }

    void testCube()
    {
        const Soup cube = makeCube(2.0);
        LightmapUnwrapOptions options;
        options.resolution = 256;
        const auto unwrap = unwrapLightmapUvs(cube.vertices, cube.indices, options);
        if (!check(unwrap.has_value(), "cube: unwraps")) {
            return;
        }
        const Summary summary = validate("cube", cube, *unwrap, options);
        check(unwrap->charts.size() == 6, "cube: one chart per face");
        check(unwrap->excludedFaces == 0 && unwrap->fitted, "cube: nothing excluded, density fitted");
        check(unwrap->vertices.size() == 24, "cube: no vertex added where charts already split");
        check(near(static_cast<float>(summary.worstStretch), 1.0f, 1e-3f), "cube: flat faces are not stretched");
        // 6 faces of 2 x 2 units at the reported density.
        const double expected = 24.0 * unwrap->texelsPerUnit * unwrap->texelsPerUnit;
        check(std::abs(summary.coveredTexels - expected) <= expected * 1e-3, "cube: texel area is world area x density^2");
        check(summary.coveredTexels > 0.3 * 256.0 * 256.0, "cube: the fit uses a fair share of the atlas");

        const auto again = unwrapLightmapUvs(cube.vertices, cube.indices, options);
        check(again && again->indices == unwrap->indices && again->vertices.size() == unwrap->vertices.size() &&
                std::memcmp(again->vertices.data(), unwrap->vertices.data(), unwrap->vertices.size() * sizeof(PackedVertex)) == 0,
            "cube: the same input gives the same atlas");

        // Unindexed: 36 vertices, the same surface.
        Soup flat;
        for (const uint32_t i : cube.indices) {
            flat.vertices.push_back(cube.vertices[i]);
        }
        const auto unindexed = unwrapLightmapUvs(flat.vertices, {}, options);
        if (check(unindexed.has_value(), "unindexed cube: unwraps")) {
            validate("unindexed cube", flat, *unindexed, options);
            check(unindexed->charts.size() == 6, "unindexed cube: one chart per face");
        }
    }

    void testDensity()
    {
        const Soup cube = makeCube(2.0);
        LightmapUnwrapOptions options;
        options.resolution = 256;
        options.texelsPerUnit = 10.0f;
        const auto asked = unwrapLightmapUvs(cube.vertices, cube.indices, options);
        if (check(asked.has_value(), "density: unwraps")) {
            const Summary summary = validate("density", cube, *asked, options);
            check(!asked->fitted && asked->texelsPerUnit == 10.0f, "density: a density that fits is kept");
            check(std::abs(summary.coveredTexels - 2400.0) <= 2.4, "density: 24 square units at 10 texels a unit");
        }
        options.texelsPerUnit = 1000.0f;
        const auto tooDense = unwrapLightmapUvs(cube.vertices, cube.indices, options);
        if (check(tooDense.has_value(), "density: too dense still unwraps")) {
            validate("too dense", cube, *tooDense, options);
            check(tooDense->fitted && tooDense->texelsPerUnit < 1000.0f, "density: one that does not fit is fitted");
        }

        // Stretched along x: the four faces along x have twice the area of the two across it.
        options.texelsPerUnit = 0.0f;
        options.scale = Vector3(2.0f, 1.0f, 1.0f);
        const auto scaled = unwrapLightmapUvs(cube.vertices, cube.indices, options);
        if (check(scaled.has_value(), "scale: unwraps")) {
            const Summary summary = validate("scale", cube, *scaled, options);
            const double expected = (4.0 * 8.0 + 2.0 * 4.0) * scaled->texelsPerUnit * scaled->texelsPerUnit;
            check(std::abs(summary.coveredTexels - expected) <= expected * 1e-3, "scale: texels follow the scaled area");
        }
    }

    void testCurved()
    {
        const Soup sphere = makeSphere(16, 24, 1.5);
        LightmapUnwrapOptions options;
        options.resolution = 512;
        const auto unwrap = unwrapLightmapUvs(sphere.vertices, sphere.indices, options);
        if (check(unwrap.has_value(), "sphere: unwraps")) {
            const Summary summary = validate("sphere", sphere, *unwrap, options);
            check(unwrap->charts.size() >= 6 && unwrap->charts.size() <= 64, "sphere: a handful of charts, not one per face");
            check(unwrap->excludedFaces == 0, "sphere: nothing excluded");
            check(unwrap->vertices.size() > sphere.vertices.size(), "sphere: vertices split where charts meet");
            double area = 0.0;
            for (size_t i = 0; i + 2 < sphere.indices.size(); i += 3) {
                area += worldArea(position(sphere.vertices[sphere.indices[i]], options.scale),
                    position(sphere.vertices[sphere.indices[i + 1]], options.scale),
                    position(sphere.vertices[sphere.indices[i + 2]], options.scale));
            }
            const double expected = area * unwrap->texelsPerUnit * unwrap->texelsPerUnit;
            check(std::abs(summary.coveredTexels - expected) <= expected * 1e-3, "sphere: charts keep the surface's area");
        }

        // One flood-filled chart would lay the helix's turns over each other.
        const Soup helix = makeHelix();
        const auto wound = unwrapLightmapUvs(helix.vertices, helix.indices, options);
        if (check(wound.has_value(), "helix: unwraps")) {
            validate("helix", helix, *wound, options);
            check(wound->charts.size() >= 3, "helix: the overlapping turns are split apart");
            check(wound->excludedFaces == 0, "helix: nothing excluded");
        }
    }

    void testEdgeCases()
    {
        Soup cube = makeCube(2.0);
        // A triangle with no area, at a corner the cube's charts cover.
        const PackedVertex corner = cube.vertices[0];
        const uint32_t base = static_cast<uint32_t>(cube.vertices.size());
        cube.vertices.insert(cube.vertices.end(), {corner, corner, corner});
        cube.indices.insert(cube.indices.end(), {base, base + 1, base + 2});
        LightmapUnwrapOptions options;
        options.resolution = 128;
        const auto unwrap = unwrapLightmapUvs(cube.vertices, cube.indices, options);
        if (check(unwrap.has_value(), "degenerate: unwraps")) {
            validate("degenerate", cube, *unwrap, options);
            check(unwrap->excludedFaces == 1 && unwrap->faceChart.back() == -1, "degenerate: the empty triangle is excluded");
            const PackedVertex& out = unwrap->vertices[unwrap->indices.back()];
            bool onChart = false;
            for (size_t i = 0; i + 3 < unwrap->indices.size(); ++i) {
                const PackedVertex& v = unwrap->vertices[unwrap->indices[i]];
                onChart = onChart || (v.px == corner.px && v.py == corner.py && v.pz == corner.pz && v.u1 == out.u1 && v.v1 == out.v1);
            }
            check(onChart, "degenerate: it takes the UV of a chart at its position");
        }

        // Both sides of one quad over the same four positions.
        Soup sheet;
        for (const double side : {1.0, -1.0}) {
            const uint32_t first = static_cast<uint32_t>(sheet.vertices.size());
            sheet.vertices.push_back(vertex(0.0, 0.0, 0.0, 0.0, 0.0, side));
            sheet.vertices.push_back(vertex(1.0, 0.0, 0.0, 0.0, 0.0, side));
            sheet.vertices.push_back(vertex(1.0, 1.0, 0.0, 0.0, 0.0, side));
            sheet.vertices.push_back(vertex(0.0, 1.0, 0.0, 0.0, 0.0, side));
            if (side > 0.0) {
                sheet.indices.insert(sheet.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
            } else {
                sheet.indices.insert(sheet.indices.end(), {first, first + 2, first + 1, first, first + 3, first + 2});
            }
        }
        const auto doubled = unwrapLightmapUvs(sheet.vertices, sheet.indices, options);
        if (check(doubled.has_value(), "double-sided: unwraps")) {
            validate("double-sided", sheet, *doubled, options);
            check(doubled->charts.size() == 2 && doubled->excludedFaces == 0, "double-sided: a chart per side");
        }

        // A strip a thousandth as wide as the cube beside it: under a texel at the fitted density.
        Soup thin = makeCube(2.0);
        const uint32_t strip = static_cast<uint32_t>(thin.vertices.size());
        thin.vertices.push_back(vertex(5.0, 0.0, 0.0, 0.0, 0.0, 1.0));
        thin.vertices.push_back(vertex(7.0, 0.0, 0.0, 0.0, 0.0, 1.0));
        thin.vertices.push_back(vertex(7.0, 0.002, 0.0, 0.0, 0.0, 1.0));
        thin.vertices.push_back(vertex(5.0, 0.002, 0.0, 0.0, 0.0, 1.0));
        thin.indices.insert(thin.indices.end(), {strip, strip + 1, strip + 2, strip, strip + 2, strip + 3});
        const auto widened = unwrapLightmapUvs(thin.vertices, thin.indices, options);
        if (check(widened.has_value() && widened->faceChart.back() >= 0, "thin strip: charted")) {
            float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
            for (size_t i = widened->indices.size() - 6; i < widened->indices.size(); ++i) {
                const PackedVertex& v = widened->vertices[widened->indices[i]];
                lo[0] = std::min(lo[0], v.u1 * 128.0f);
                hi[0] = std::max(hi[0], v.u1 * 128.0f);
                lo[1] = std::min(lo[1], v.v1 * 128.0f);
                hi[1] = std::max(hi[1], v.v1 * 128.0f);
            }
            check(std::min(hi[0] - lo[0], hi[1] - lo[1]) >= 2.0f - 1e-3f, "thin strip: at least two texels wide in the atlas");
            check(0.002f * widened->texelsPerUnit < 1.0f, "thin strip: it would have been under a texel wide");
            LightmapUnwrapOptions exact = options;
            exact.minChartTexels = 0.0f;
            const auto narrow = unwrapLightmapUvs(thin.vertices, thin.indices, exact);
            check(narrow && validate("thin strip, no minimum", thin, *narrow, exact).worstStretch < 1.01, "the minimum off keeps the density uniform");
        }

        const Soup plain = makeCube(1.0);
        options.resolution = 8;
        options.padding = 4;
        check(!unwrapLightmapUvs(plain.vertices, plain.indices, options), "an atlas the gutter fills is refused");
        options.resolution = 16;
        options.padding = 3;
        check(!unwrapLightmapUvs(plain.vertices, plain.indices, options), "charts that cannot fit are refused");
        options.resolution = 64;
        options.padding = 1;
        const auto empty = unwrapLightmapUvs({}, {}, options);
        check(empty && empty->vertices.empty() && empty->charts.empty(), "an empty mesh is an empty atlas");
    }

    void testMesh()
    {
        StubGraphicsDevice device({.cpuBuffers = true, .keepIndexData = true});
        const auto format = std::make_shared<VertexFormat>(56, VertexFormat::standardElements(), true, false);
        const Soup cube = makeCube(2.0);
        const auto mesh = createPackedMesh(device, format, cube.vertices, cube.indices, Vector3(-1.0f, -1.0f, -1.0f),
            Vector3(1.0f, 1.0f, 1.0f));
        LightmapUnwrapOptions options;
        options.resolution = 128;
        LightmapUnwrap unwrap;
        const auto unwrapped = mesh ? unwrapLightmapMesh(device, *mesh, options, &unwrap) : nullptr;
        if (!check(unwrapped != nullptr, "mesh: a packed mesh unwraps")) {
            return;
        }
        validate("mesh", cube, unwrap, options);
        const auto vertexBuffer = unwrapped->getVertexBuffer();
        const Primitive primitive = unwrapped->getPrimitive();
        check(primitive.indexed && primitive.count == 36 && primitive.type == PrimitiveType::PRIMITIVE_TRIANGLES,
            "mesh: the copy draws the same triangles");
        bool stored = vertexBuffer && vertexBuffer->storage().size() == unwrap.vertices.size() * sizeof(PackedVertex) &&
            std::memcmp(vertexBuffer->storage().data(), unwrap.vertices.data(), vertexBuffer->storage().size()) == 0;
        check(stored, "mesh: the copy's vertex buffer holds the unwrapped vertices");
        check(unwrapped->aabb().halfExtents().getX() == 1.0f, "mesh: bounds kept");

        // The copy is itself a packed mesh: its 16-bit indices read back to the same atlas.
        LightmapUnwrap second;
        check(unwrapLightmapMesh(device, *unwrapped, options, &second) != nullptr && second.charts.size() == 6 &&
                second.vertices.size() == unwrap.vertices.size(),
            "mesh: an unwrapped mesh unwraps again to the same charts");

        const auto skinned = std::make_shared<VertexFormat>(88, VertexFormat::skinnedElements(), true, false);
        VertexBufferOptions vbOptions;
        vbOptions.data.assign(88 * 3, 0);
        Mesh other;
        other.setVertexBuffer(device.createVertexBuffer(skinned, 3, vbOptions));
        check(unwrapLightmapMesh(device, other, options) == nullptr, "mesh: another vertex layout is refused");
    }
}

int main()
{
    testMesh();
    testCube();
    testDensity();
    testCurved();
    testEdgeCases();
    return finish("lightmap-unwrap");
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 15.09.2026
//
// Per-vertex tangent frames by Lengyel's method.
//
// DEVIATION: cross(n, t) * w points toward DECREASING v (the image's top row, where a normal
// map's green points), the frame upstream's renders actually use, not its calculateTangents'.
//
// DEVIATION: a tangent vanishing after orthogonalisation falls back to an axis perpendicular
// to the normal instead of NaN.
//
#pragma once

#include <cstdint>
#include <vector>

namespace visutwin::canvas
{
    /// Smooth normals, each face weighted equally (unit face normals summed); a vertex on no
    /// valid triangle keeps a zero normal rather than NaN.
    std::vector<float> calculateNormals(const std::vector<float>& positions, const std::vector<uint32_t>& indices);

    /// Tangents as xyzw per vertex (`bitangent = cross(n, t.xyz) * t.w`).
    std::vector<float> calculateTangents(const std::vector<float>& positions,
        const std::vector<float>& normals, const std::vector<float>& uvs,
        const std::vector<uint32_t>& indices);
}

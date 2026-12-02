// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.09.2026
//
#pragma once

#include <cstddef>
#include <cstdint>

namespace visutwin::canvas
{
    /// Number of density bins GSplatSorter distributes its sort-key bits over.
    inline constexpr int GSPLAT_SORT_BINS = 32;

    /**
     * The per-splat half of the splat depth sort: projects each centre on the sort direction
     * and maps the depth to a counting-sort key through GSplatSorter's density-shaped bins.
     */
    struct GSplatSortKeyParams
    {
        float dx = 0.0f, dy = 0.0f, dz = 0.0f;  ///< sort direction
        float minDist = 0.0f;                   ///< projected distance of the nearest bound corner
        float invBinRange = 0.0f;               ///< GSPLAT_SORT_BINS / (maxDist - minDist)
        const uint32_t* binBase = nullptr;      ///< first key of each bin
        const uint32_t* binDivider = nullptr;   ///< number of keys in each bin
        uint32_t bucketCount = 1;               ///< keys are in [0, bucketCount)
    };

    /**
     * Writes one key per splat. `centers` is xyz per splat.
     *
     * SIMD where available (SSE2, NEON), else the scalar reference; the two must agree bit for
     * bit, which is why the implementation is compiled with -ffp-contract=off.
     */
    void computeGSplatSortKeys(const float* centers, size_t count,
        const GSplatSortKeyParams& params, uint32_t* outKeys);

    /// The scalar reference `computeGSplatSortKeys` must match. Public for its test.
    void computeGSplatSortKeysScalar(const float* centers, size_t count,
        const GSplatSortKeyParams& params, uint32_t* outKeys);

    /// Which implementation `computeGSplatSortKeys` compiled to: "sse2", "neon" or "scalar".
    const char* gsplatSortKeysBackend();
}

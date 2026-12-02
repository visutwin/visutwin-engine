// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
// The particle sort's uniform block (kernel: programs/particle-sort.slang). One workgroup keys
// the pool (minus squared distance, life, or minus life) and bitonic-sorts it rounded up to a
// power of two, so every stage's barrier is a workgroup barrier and the sort is one dispatch.
//
// Bindings by Compute's name order: "order", "particles", "sortKeys" at 0-2, the block at 3.
//
#pragma once

#include <cstdint>

namespace visutwin::canvas::particle_sort_shaders
{
    struct alignas(16) SortUniforms
    {
        float cameraPosition[4];   // xyz the camera, in the particles' space; w the sort mode
        float counts[4];           // x particle count, y the power of two sorted over
    };
    static_assert(sizeof(SortUniforms) == 32);
}

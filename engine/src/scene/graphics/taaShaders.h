// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.09.2026
//
// The uniform block of the TAA resolve (taa.slang). Textures: 0 source, 1 history, 2 scene depth.
//
#pragma once

#include <cstdint>

namespace visutwin::canvas::taa_shaders
{
    /**
     * Matches TaaParams in taa.slang. Only mat4 and vec4 members, so MSL and std140 agree with no
     * padding.
     */
    struct alignas(16) TaaUniforms
    {
        float viewProjectionPrevious[16];  // offset   0
        float viewProjectionInverse[16];   // offset  64
        float jitters[4];                  // offset 128
        float texSizeFlags[4];             // offset 144  xy = size, z = highQuality, w = historyValid
        float cameraParams[4];             // offset 160
        float blendParams[4];              // offset 176  x = display exposure (1 without tone mapping)
    };
    static_assert(sizeof(TaaUniforms) == 192);

}

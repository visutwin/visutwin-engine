// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.09.2026
//
// The uniform blocks of the environment bakes (env-equirect-to-cube, env-reproject,
// env-convolve), quad effects drawn in an offline scope.
//
#pragma once

#include <cstdint>

namespace visutwin::canvas::env_shaders
{
    /// Scalars only, so MSL and std140 pack it alike.
    struct alignas(16) EquirectToCubeUniforms
    {
        uint32_t face = 0u;        // 0..5, the cube face being rendered
        uint32_t decodeSrgb = 0u;  // decode the source from gamma before writing
        uint32_t encodeRgbp = 0u;  // write RGBP (an 8-bit cube holding HDR) instead of linear
        uint32_t _pad1 = 0u;
    };
    static_assert(sizeof(EquirectToCubeUniforms) == 16);

    /// One level of one face from the source's level 0 (env-cube-mips.slang).
    struct alignas(16) CubeMipsUniforms
    {
        uint32_t face = 0u;
        uint32_t level = 0u;
        uint32_t sourceSize = 1u;
        /// 0: source to target; 1: the source's linear average, not encoded; 2: from such an average.
        uint32_t stage = 0u;
    };
    static_assert(sizeof(CubeMipsUniforms) == 16);

    /// `uvMod` applies the seam expansion; projection ids are TextureProjection's.
    struct alignas(16) ReprojectUniforms
    {
        float uvMod[4] = {1.0f, 1.0f, 0.0f, 0.0f};
        uint32_t sourceProjection = 2u;
        uint32_t encodeRgbp = 0u;
        uint32_t decodeSrgb = 0u;
        uint32_t targetProjection = 2u;
    };
    static_assert(sizeof(ReprojectUniforms) == 32);

    struct alignas(16) ConvolveUniforms
    {
        float uvMod[4] = {1.0f, 1.0f, 0.0f, 0.0f};
        uint32_t encodeRgbp = 0u;
        uint32_t decodeSrgb = 0u;
        uint32_t numSamples = 0u;
        uint32_t weightByNoL = 0u;
        uint32_t targetProjection = 2u;   // TextureProjection: equirect, or octahedral
        uint32_t pad[3] = {};
    };
    static_assert(sizeof(ConvolveUniforms) == 48);

}

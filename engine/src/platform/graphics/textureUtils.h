// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.09.2025
//

#pragma once

#include <cstddef>
#include <cstdint>

#include "constants.h"

namespace visutwin::canvas
{
    class TextureUtils
    {
    public:
        static uint32_t calcLevelDimension(uint32_t dimension, uint32_t mipLevel);

        static uint32_t calcMipLevelsCount(uint32_t width, uint32_t height, uint32_t depth = 1);

        /**
         * Bytes of one mip level of one face or slice; block-compressed formats as whole blocks.
         * 0 for a format the table does not describe.
         */
        static size_t calcLevelGpuSize(uint32_t width, uint32_t height, uint32_t depth,
            PixelFormat format);

        /**
         * Total bytes over levels, cube faces and array slices: content size, a lower bound on
         * the allocation. `numLevels` comes from the caller so the figure added at creation
         * matches the one subtracted at release.
         */
        static size_t calcGpuSize(uint32_t width, uint32_t height, uint32_t depth,
            uint32_t numLevels, bool cubemap, uint32_t arrayLength, PixelFormat format);
    };
}

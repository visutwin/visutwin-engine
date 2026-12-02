// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.09.2025
//
#include "textureUtils.h"

#include <algorithm>

namespace visutwin::canvas
{
    uint32_t TextureUtils::calcLevelDimension(const uint32_t dimension, const uint32_t mipLevel)
    {
        return std::max(dimension >> mipLevel, 1u);
    }

    uint32_t TextureUtils::calcMipLevelsCount(uint32_t width, uint32_t height, uint32_t depth) {
        uint32_t maxDimension = std::max({width, height, depth});
        if (maxDimension == 0) {
            return 1;
        }

        uint32_t levels = 1;
        while (maxDimension > 1) {
            maxDimension >>= 1;
            levels++;
        }

        return levels;
    }

    size_t TextureUtils::calcLevelGpuSize(const uint32_t width, const uint32_t height,
        const uint32_t depth, const PixelFormat format)
    {
        const uint32_t levelWidth = std::max(width, 1u);
        const uint32_t levelHeight = std::max(height, 1u);
        const uint32_t levelDepth = std::max(depth, 1u);

        // Block-compressed first: they have no bytes per pixel, so size() would answer 0.
        if (const uint32_t blockSize = compressedPixelFormatBlockSize(format); blockSize > 0) {
            const uint32_t blockWidth = std::max(compressedPixelFormatBlockWidth(format), 1u);
            const uint32_t blockHeight = std::max(compressedPixelFormatBlockHeight(format), 1u);

            // Edge blocks are stored whole, so a chain's tail never shrinks below one block.
            const size_t blocksWide = (levelWidth + blockWidth - 1u) / blockWidth;
            const size_t blocksHigh = (levelHeight + blockHeight - 1u) / blockHeight;

            return blocksWide * blocksHigh * blockSize * levelDepth;
        }

        const uint32_t bytesPerPixel = pixelFormatBytesPerPixel(format);
        if (bytesPerPixel == 0) {
            // Not in the format table (DEPTHSTENCIL: a backend probe). Zero, never a guess that
            // would have to be unwound on release.
            return 0;
        }

        return static_cast<size_t>(levelWidth) * levelHeight * levelDepth * bytesPerPixel;
    }

    size_t TextureUtils::calcGpuSize(const uint32_t width, const uint32_t height,
        const uint32_t depth, const uint32_t numLevels, const bool cubemap,
        const uint32_t arrayLength, const PixelFormat format)
    {
        // arrayLength 0 means not an array: one slice.
        const uint32_t slices = std::max(arrayLength, 1u) * (cubemap ? 6u : 1u);
        const uint32_t levels = std::max(numLevels, 1u);

        size_t total = 0;
        for (uint32_t level = 0; level < levels; ++level) {
            // A volume's depth halves per level; an array's slice count does not.
            total += calcLevelGpuSize(
                calcLevelDimension(width, level),
                calcLevelDimension(height, level),
                calcLevelDimension(depth, level),
                format);
        }

        return total * slices;
    }
}

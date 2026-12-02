// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 31.10.2026
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "platform/graphics/constants.h"

namespace visutwin::canvas
{
    /** Per face (6 for a cubemap) one blob per mip level, for Texture::setLevelData(). */
    struct DdsImage
    {
        bool valid = false;
        PixelFormat format = PixelFormat::PIXELFORMAT_RGBA8;
        uint32_t width = 0;
        uint32_t height = 0;
        bool cubemap = false;
        /// faces[face][level]
        std::vector<std::vector<std::vector<uint8_t>>> faces;
        uint32_t levelCount() const { return faces.empty() ? 0u : static_cast<uint32_t>(faces[0].size()); }
    };

    /**
     * DXT1/3/5, half and float RGBA, and 32/24-bit RGB(A) / BGR(A) widened or reordered to RGBA8,
     * with mips and cubemaps. ETC1, PVRTC and DX10 headers are refused.
     */
    class DdsParser
    {
    public:
        /** True when the byte stream starts with the DDS magic. */
        static bool isDds(const uint8_t* data, size_t size);

        static DdsImage parse(const uint8_t* data, size_t size, const std::string& debugName);

        /** DXT1/3/5 to RGBA8, rows top first, for a device that cannot sample the format. */
        static bool decodeBlocks(PixelFormat format, const uint8_t* blocks, size_t size, uint32_t width,
            uint32_t height, std::vector<uint8_t>& rgba);
    };
}

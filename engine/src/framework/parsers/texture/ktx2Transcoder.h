// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "platform/graphics/constants.h"

namespace visutwin::canvas
{
    /** Transcoded KTX2: one block-compressed blob per mip level, for Texture::setLevelData(). */
    struct TranscodedTexture
    {
        bool valid = false;
        PixelFormat format = PixelFormat::PIXELFORMAT_ASTC_4x4;
        uint32_t width = 0;
        uint32_t height = 0;
        bool hasAlpha = false;
        std::vector<std::vector<uint8_t>> levels;  ///< One entry per mip level.
    };

    /**
     * KTX2 (Basis Universal: ETC1S or UASTC) transcoding to a GPU block format. Safe on the loader
     * thread.
     */
    class Ktx2Transcoder
    {
    public:
        /** True when the byte stream starts with the KTX2 identifier. */
        static bool isKtx2(const uint8_t* data, size_t size);

        /** Every mip level. Pass the device's preferredCompressedRgbaFormat(): the ASTC default is wrong
         *  on every desktop GPU. */
        static TranscodedTexture transcode(const uint8_t* data, size_t size,
            const std::string& debugName,
            PixelFormat targetFormat = PixelFormat::PIXELFORMAT_ASTC_4x4);
    };
}

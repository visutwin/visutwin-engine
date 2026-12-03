// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.08.2026
//
#include "screenshot.h"

#include <algorithm>
#include <cmath>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    bool writeScreenshotPng(const std::string& path, const uint32_t width,
        const uint32_t height, const uint32_t rowPitch, const uint8_t* pixels,
        const bool swapRedBlue)
    {
        if (path.empty() || width == 0 || height == 0 || !pixels) {
            spdlog::error("Screenshot: nothing to write for '{}'", path);
            return false;
        }

        std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4u);
        for (uint32_t y = 0; y < height; ++y) {
            const uint8_t* src = pixels + static_cast<size_t>(y) * rowPitch;
            uint8_t* dst = rgba.data() + static_cast<size_t>(y) * width * 4u;
            for (uint32_t x = 0; x < width; ++x) {
                const uint8_t b0 = src[x * 4u + 0u];
                const uint8_t b1 = src[x * 4u + 1u];
                const uint8_t b2 = src[x * 4u + 2u];
                dst[x * 4u + 0u] = swapRedBlue ? b2 : b0;
                dst[x * 4u + 1u] = b1;
                dst[x * 4u + 2u] = swapRedBlue ? b0 : b2;
                dst[x * 4u + 3u] = 255u;
            }
        }

        if (stbi_write_png(path.c_str(), static_cast<int>(width),
                static_cast<int>(height), 4, rgba.data(),
                static_cast<int>(width * 4u)) == 0) {
            spdlog::error("Screenshot: failed to write '{}'", path);
            return false;
        }
        spdlog::info("Screenshot written: {} ({}x{})", path, width, height);
        return true;
    }

    namespace
    {
        float halfToFloat(const uint16_t bits)
        {
            const int sign = (bits >> 15) & 1;
            const int exponent = (bits >> 10) & 0x1f;
            const int mantissa = bits & 0x3ff;
            float value;
            if (exponent == 0) {
                value = std::ldexp(static_cast<float>(mantissa), -24);
            } else if (exponent == 31) {
                value = mantissa ? 0.0f : INFINITY;
            } else {
                value = std::ldexp(static_cast<float>(mantissa | 0x400), exponent - 25);
            }
            return sign ? -value : value;
        }
    }

    void screenshotFromHalfFloat(const uint16_t* rgbaHalf, uint8_t* rgba8, const size_t count)
    {
        size_t above = 0;
        float brightest = 0.0f;
        for (size_t pixel = 0; pixel < count; ++pixel) {
            float pixelMax = 0.0f;
            for (size_t c = 0; c < 4; ++c) {
                const float value = halfToFloat(rgbaHalf[pixel * 4 + c]);
                if (c < 3) {
                    pixelMax = std::max(pixelMax, value);
                }
                rgba8[pixel * 4 + c] = static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
            }
            above += pixelMax > 1.0f ? 1 : 0;
            brightest = std::max(brightest, pixelMax);
        }
        // The encoded value; linear brightness is its sRGB decode.
        spdlog::info("HDR screenshot: {} of {} pixels above SDR white, brightest encoded value {:.3f}",
            above, count, brightest);
    }
}

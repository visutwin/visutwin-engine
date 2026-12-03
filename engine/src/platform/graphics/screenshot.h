// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.08.2026
//
// Backbuffer capture helpers shared by the graphics backends.
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace visutwin::canvas
{
    /**
     * Writes a captured back buffer (8-bit RGBA or BGRA, tightly packed or `rowPitch`-strided) to
     * a PNG, alpha forced opaque. False, logged, on failure; never throws.
     */
    bool writeScreenshotPng(const std::string& path, uint32_t width, uint32_t height,
        uint32_t rowPitch, const uint8_t* pixels, bool swapRedBlue);

    /// An HDR back buffer's RGBA half floats (gamma-encoded extended sRGB) as 8-bit RGBA, clamped
    /// to SDR white: `count` pixels, tightly packed. Logs how many pixels were above SDR white.
    void screenshotFromHalfFloat(const uint16_t* rgbaHalf, uint8_t* rgba8, size_t count);
}

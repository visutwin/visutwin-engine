// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
// The exact CPU mip chain of an 8-bit texture with only its top level (Texture::upload): 2x2 box
// averages, rounded; an sRGB texture's colour channels averaged in LINEAR light, as hardware sRGB
// mips are. The GPU blit generators drift a count or two over a deep chain.
//
#pragma once

#include <cstdint>
#include <vector>

namespace visutwin::canvas
{
    /// Levels 1 .. levels - 1 from a tightly packed level 0, each max(1, size / 2) per axis. With
    /// `srgb`, the first three channels average in linear light.
    std::vector<std::vector<uint8_t>> generateMipChain8(const uint8_t* level0, uint32_t width, uint32_t height,
        uint32_t channels, bool srgb, uint32_t levels);
}

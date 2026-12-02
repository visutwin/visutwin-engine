// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.10.2026
//
// The sampler state a texture is read through: its address modes and filters with the device's
// anisotropy (W is a volume's own, else repeat). ONE mapping both backends build their samplers
// from, so a texture wraps and filters the same on both.
//
// DEVIATION: mips always blend linearly; the min filter picks only the filter within a level
// (upstream's FILTER_NEAREST / LINEAR switch mips off, *_MIPMAP_NEAREST picks a level).
//
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>

#include "constants.h"
#include "texture.h"

namespace visutwin::canvas
{
    struct TextureSamplerState
    {
        enum class Filter : uint8_t
        {
            Nearest = 0,
            Linear = 1
        };

        AddressMode addressU = ADDRESS_REPEAT;
        AddressMode addressV = ADDRESS_REPEAT;
        AddressMode addressW = ADDRESS_REPEAT;
        Filter minFilter = Filter::Linear;
        Filter magFilter = Filter::Linear;
        Filter mipFilter = Filter::Linear;
        // 1: no anisotropic filtering. Never below 1.
        float maxAnisotropy = 1.0f;

        bool operator==(const TextureSamplerState&) const = default;

        /// Equal keys exactly when the states are equal.
        [[nodiscard]] uint64_t key() const
        {
            return (static_cast<uint64_t>(std::bit_cast<uint32_t>(maxAnisotropy)) << 32) |
                   static_cast<uint64_t>(static_cast<uint32_t>(addressU) & 0xFFu) |
                   (static_cast<uint64_t>(static_cast<uint32_t>(addressV) & 0xFFu) << 8) |
                   (static_cast<uint64_t>(minFilter) << 16) |
                   (static_cast<uint64_t>(magFilter) << 17) |
                   (static_cast<uint64_t>(mipFilter) << 18) |
                   (static_cast<uint64_t>(static_cast<uint32_t>(addressW) & 0xFFu) << 24);
        }
    };

    /// The filter WITHIN a mip level that a FilterMode asks for.
    [[nodiscard]] constexpr TextureSamplerState::Filter textureSamplerFilter(const FilterMode mode)
    {
        switch (mode) {
        case FilterMode::FILTER_NEAREST:
        case FilterMode::FILTER_NEAREST_MIPMAP_NEAREST:
        case FilterMode::FILTER_NEAREST_MIPMAP_LINEAR:
            return TextureSamplerState::Filter::Nearest;
        default:
            return TextureSamplerState::Filter::Linear;
        }
    }

        /// DEVIATION: every texture gets the device's full anisotropy (upstream: 1), or oblique
        /// ground textures smear.
    [[nodiscard]] inline TextureSamplerState textureSamplerState(const AddressMode addressU,
        const AddressMode addressV, const FilterMode minFilter, const FilterMode magFilter,
        const float deviceMaxAnisotropy)
    {
        TextureSamplerState state;
        state.addressU = addressU;
        state.addressV = addressV;
        state.minFilter = textureSamplerFilter(minFilter);
        state.magFilter = textureSamplerFilter(magFilter);
        state.mipFilter = TextureSamplerState::Filter::Linear;
        state.maxAnisotropy = std::max(deviceMaxAnisotropy, 1.0f);
        return state;
    }

    [[nodiscard]] inline TextureSamplerState textureSamplerState(const Texture& texture,
        const float deviceMaxAnisotropy)
    {
        TextureSamplerState state = textureSamplerState(texture.addressU(), texture.addressV(),
            texture.minFilter(), texture.magFilter(), deviceMaxAnisotropy);
        if (texture.isVolume()) {
            state.addressW = texture.addressW();
        }
        return state;
    }

    /// Repeat, trilinear: Metal's default material sampler is made from exactly this.
    [[nodiscard]] inline TextureSamplerState defaultTextureSamplerState(const float deviceMaxAnisotropy)
    {
        return textureSamplerState(ADDRESS_REPEAT, ADDRESS_REPEAT, FilterMode::FILTER_LINEAR_MIPMAP_LINEAR,
            FilterMode::FILTER_LINEAR, deviceMaxAnisotropy);
    }
}

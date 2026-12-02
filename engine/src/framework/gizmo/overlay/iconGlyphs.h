// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 24.10.2026
//
// The icon glyphs the overlay gizmos mark entities with, and their per-device textures (white,
// coverage in alpha).
//
// DEVIATION: the SVG drawings are spelled as strokes and fills in a 24 x 24 box (y down) and
// rasterised on the CPU, there being no browser to rasterise SVG.
//
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Texture;

    /// An entity with several of the components shows the first glyph in this order.
    enum class OverlayIcon
    {
        Camera,
        Light,
        AudioListener,
        Sound,
        ParticleSystem,
        Anim,
        Animation,
        Script,
        Count
    };

    constexpr size_t kOverlayIconCount = static_cast<size_t>(OverlayIcon::Count);

    /// The icon's name ('camera', 'light', 'audiolistener', ...).
    const char* overlayIconName(OverlayIcon icon);

    /// The glyph as `size` x `size` RGBA8 pixels, top row first: white, its coverage in alpha.
    std::vector<uint8_t> rasterizeOverlayIcon(OverlayIcon icon, int size);

    /// Every glyph's texture on a device, shared while anything holds them.
    struct OverlayIconTextures
    {
        std::array<std::shared_ptr<Texture>, kOverlayIconCount> textures;
    };
    std::shared_ptr<OverlayIconTextures> getOverlayIconTextures(const std::shared_ptr<GraphicsDevice>& device);
}

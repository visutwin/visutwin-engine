// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.12.2026
//
// The widget kit's shapes, drawn on the CPU into one white, antialiased RGBA8 image, so the kit
// needs no art file: a rounded rectangle (9-sliced), a circle, a check mark and a triangle
// pointing down, each in a cell of kWidgetCell pixels along one row. Elements tint them.
//
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "core/math/vector4.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Sprite;
    class Texture;
    class TextureAtlas;
}

namespace visutwin::canvas::ui
{
    inline constexpr uint32_t kWidgetCell = 64;
    /// The rounded rectangle's corner radius in pixels: its 9-slice border.
    inline constexpr float kWidgetCornerPixels = 16.0f;

    enum class WidgetShape
    {
        Rounded,
        Circle,
        Check,
        Triangle,
        /// Opaque across its middle half, fading to nothing at its top and bottom edges: a
        /// chart's stroke crosses it, so the stroke's edges are smooth. Its middle row is solid.
        Line
    };

    inline constexpr std::array<std::string_view, 5> kWidgetShapeNames = {"rounded", "circle", "check", "triangle",
                                                                          "line"};

    /// Rows top first, four bytes a pixel, white with the shape's coverage as alpha.
    struct WidgetImage
    {
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> rgba;

        /// The alpha at (x, y), y down from the top row.
        [[nodiscard]] uint8_t alpha(const uint32_t x, const uint32_t y) const { return rgba[(y * width + x) * 4 + 3]; }
    };

    [[nodiscard]] WidgetImage rasterizeWidgetShapes();

    /// A shape's frame in the atlas: x, y from the image BOTTOM, width, height, in pixels.
    [[nodiscard]] Vector4 widgetShapeRect(WidgetShape shape);

    /// The texture, atlas and sprites of the shapes. The rounded sprite is sliced so its corners
    /// are `cornerRadius` screen units at any size; the others stretch to their element.
    class WidgetAtlas
    {
    public:
        WidgetAtlas(GraphicsDevice* device, float cornerRadius);
        ~WidgetAtlas();

        WidgetAtlas(const WidgetAtlas&) = delete;
        WidgetAtlas& operator=(const WidgetAtlas&) = delete;

        [[nodiscard]] const std::shared_ptr<Sprite>& sprite(WidgetShape shape) const
        {
            return _sprites[static_cast<size_t>(shape)];
        }
        [[nodiscard]] Texture* texture() const { return _texture.get(); }

    private:
        std::unique_ptr<Texture> _texture;
        std::shared_ptr<TextureAtlas> _atlas;
        std::array<std::shared_ptr<Sprite>, kWidgetShapeNames.size()> _sprites;
    };
}

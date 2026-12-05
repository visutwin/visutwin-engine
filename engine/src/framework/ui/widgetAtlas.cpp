// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.12.2026
//
#include "widgetAtlas.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "core/math/vector2.h"
#include "platform/graphics/texture.h"
#include "scene/sprite.h"
#include "scene/textureAtlas.h"

namespace visutwin::canvas::ui
{
    namespace
    {
        constexpr int kSamples = 4;

        float segmentDistance(const float px, const float py, const float ax, const float ay, const float bx,
                              const float by)
        {
            const float dx = bx - ax;
            const float dy = by - ay;
            const float t = std::clamp(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
            return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
        }

        float edge(const float px, const float py, const float ax, const float ay, const float bx, const float by)
        {
            return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
        }

        /// Whether the point (cell pixels, y down) is inside the shape.
        bool inside(const WidgetShape shape, const float x, const float y)
        {
            constexpr auto size = static_cast<float>(kWidgetCell);
            switch (shape) {
            case WidgetShape::Rounded: {
                // The corners are quarter circles of the slice border's radius, so the slices
                // join without a seam.
                constexpr float r = kWidgetCornerPixels;
                const float cx = std::clamp(x, r, size - r);
                const float cy = std::clamp(y, r, size - r);
                return std::hypot(x - cx, y - cy) <= r;
            }
            case WidgetShape::Circle:
                return std::hypot(x - size * 0.5f, y - size * 0.5f) <= size * 0.5f - 2.0f;
            case WidgetShape::Check:
                return std::min(segmentDistance(x, y, 14.0f, 33.0f, 27.0f, 46.0f),
                                segmentDistance(x, y, 27.0f, 46.0f, 51.0f, 19.0f)) <= 4.5f;
            case WidgetShape::Line:
                return false;   // not sampled: rasterizeWidgetShapes writes its profile
            case WidgetShape::Triangle: {
                const float a = edge(x, y, 14.0f, 22.0f, 50.0f, 22.0f);
                const float b = edge(x, y, 50.0f, 22.0f, 32.0f, 44.0f);
                const float c = edge(x, y, 32.0f, 44.0f, 14.0f, 22.0f);
                return (a >= 0.0f && b >= 0.0f && c >= 0.0f) || (a <= 0.0f && b <= 0.0f && c <= 0.0f);
            }
            }
            return false;
        }
    }

    WidgetImage rasterizeWidgetShapes()
    {
        WidgetImage image;
        image.width = kWidgetCell * static_cast<uint32_t>(kWidgetShapeNames.size());
        image.height = kWidgetCell;
        image.rgba.assign(static_cast<size_t>(image.width) * image.height * 4, 255);
        for (size_t s = 0; s < kWidgetShapeNames.size(); ++s) {
            const auto shape = static_cast<WidgetShape>(s);
            for (uint32_t y = 0; y < kWidgetCell; ++y) {
                for (uint32_t x = 0; x < kWidgetCell; ++x) {
                    if (shape == WidgetShape::Line) {
                        // Across the cell: 0 at the edges, 1 from a quarter in to three quarters.
                        constexpr auto half = static_cast<float>(kWidgetCell) * 0.5f;
                        const float t = std::abs(static_cast<float>(y) + 0.5f - half) / half;
                        const float alpha = std::clamp((1.0f - t) * 2.0f, 0.0f, 1.0f);
                        const size_t pixel = (static_cast<size_t>(y) * image.width + s * kWidgetCell + x) * 4;
                        image.rgba[pixel + 3] = static_cast<uint8_t>(std::lround(alpha * 255.0f));
                        continue;
                    }
                    int covered = 0;
                    for (int sy = 0; sy < kSamples; ++sy) {
                        for (int sx = 0; sx < kSamples; ++sx) {
                            covered += inside(shape, static_cast<float>(x) + (static_cast<float>(sx) + 0.5f) / kSamples,
                                              static_cast<float>(y) + (static_cast<float>(sy) + 0.5f) / kSamples);
                        }
                    }
                    const size_t pixel = (static_cast<size_t>(y) * image.width + s * kWidgetCell + x) * 4;
                    image.rgba[pixel + 3] = static_cast<uint8_t>(covered * 255 / (kSamples * kSamples));
                }
            }
        }
        return image;
    }

    Vector4 widgetShapeRect(const WidgetShape shape)
    {
        constexpr auto size = static_cast<float>(kWidgetCell);
        return {static_cast<float>(shape) * size, 0.0f, size, size};
    }

    WidgetAtlas::WidgetAtlas(GraphicsDevice* device, const float cornerRadius)
    {
        const WidgetImage image = rasterizeWidgetShapes();
        _texture = std::make_unique<Texture>(device, TextureOptions{.width = image.width, .height = image.height,
                                                                    .format = PixelFormat::PIXELFORMAT_RGBA8,
                                                                    .mipmaps = true, .name = "widget-kit-shapes"});
        _texture->setLevelData(0, image.rgba.data(), image.rgba.size());
        _texture->upload();

        _atlas = std::make_shared<TextureAtlas>();
        _atlas->setTexture(_texture.get());
        for (size_t s = 0; s < kWidgetShapeNames.size(); ++s) {
            const auto shape = static_cast<WidgetShape>(s);
            const float border = shape == WidgetShape::Rounded ? kWidgetCornerPixels : 0.0f;
            _atlas->setFrame(std::string(kWidgetShapeNames[s]), {.rect = widgetShapeRect(shape),
                                                                 .pivot = Vector2(0.5f, 0.5f),
                                                                 .border = Vector4(border, border, border, border)});
            const bool sliced = shape == WidgetShape::Rounded;
            _sprites[s] = std::make_shared<Sprite>(_atlas, std::vector<std::string>{std::string(kWidgetShapeNames[s])},
                                                   sliced ? kWidgetCornerPixels / std::max(cornerRadius, 0.5f) : 1.0f,
                                                   sliced ? SpriteRenderMode::Sliced : SpriteRenderMode::Simple);
        }
    }

    WidgetAtlas::~WidgetAtlas() = default;
}

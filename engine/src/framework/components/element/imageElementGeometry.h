// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.09.2026
//
// The geometry an image element draws, in its local space (origin at the pivot, y up), as pure
// functions. DEVIATION: the 9-slice grid upstream builds in its vertex shader is built on the CPU
// from the same formulas; it shrinks when the element is narrower than twice its LEFT (bottom on
// y) border, as upstream. Frame rects are measured from the image BOTTOM, so v = 1 - y / height.
//
#pragma once

#include <cstdint>
#include <vector>

#include "core/math/vector2.h"
#include "core/math/vector4.h"

namespace visutwin::canvas
{
    struct TextureAtlasFrame;

    /// How an image fits its element: stretch, contain or cover.
    enum class ElementFitMode
    {
        Stretch,
        Contain,
        Cover
    };

    struct ImageVertex
    {
        float x = 0.0f;
        float y = 0.0f;
        float u = 0.0f;
        float v = 0.0f;
    };

    struct ImageGeometry
    {
        std::vector<ImageVertex> vertices;
        std::vector<uint32_t> indices;
    };

    /// The drawn size under `fitMode`; an `aspect` <= 0 (unknown) stretches.
    Vector2 fitImageSize(float width, float height, float aspect, ElementFitMode fitMode);

    /// One quad about `pivot`. `uvRect` is x, y (from the BOTTOM), width, height as fractions
    /// of the texture.
    ImageGeometry buildSimpleImageGeometry(const Vector2& size, const Vector2& pivot, const Vector4& uvRect);

    /// The 9-slice grid of `frame` (in pixels).
    ImageGeometry buildSlicedImageGeometry(const Vector2& size, const Vector2& pivot, const TextureAtlasFrame& frame,
                                           float textureWidth, float textureHeight, float pixelsPerUnit);

    /// The 9-slice grid with the centre and edge strips REPEATING the inner region at its
    /// natural size from its left and bottom edges, the last tile cut short. DEVIATION: one
    /// quad per tile, where upstream tiles per fragment.
    ImageGeometry buildTiledImageGeometry(const Vector2& size, const Vector2& pivot, const TextureAtlasFrame& frame,
                                          float textureWidth, float textureHeight, float pixelsPerUnit);
}

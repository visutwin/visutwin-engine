// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
// The intermediate of the post-processing passes: a linear, clamped, mip-less colour texture and
// a colour-only target over it. The target only points at the texture: keep both alive.
//
#pragma once

#include <memory>
#include <string>

#include "platform/graphics/constants.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class RenderTarget;
    class Texture;

    struct ColorTarget
    {
        std::shared_ptr<Texture> texture;
        std::shared_ptr<RenderTarget> target;
    };

    std::shared_ptr<Texture> createColorTexture(GraphicsDevice* device, const std::string& name,
        PixelFormat format, int width = 1, int height = 1);

    /// Named `targetName`, or the texture's name when that is empty.
    ColorTarget createColorTarget(GraphicsDevice* device, const std::string& name, PixelFormat format,
        int width = 1, int height = 1, const std::string& targetName = {});
}

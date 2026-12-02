// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.09.2026
//
// Destination management for the scene grabs: allocating, resizing and matching the format of
// the texture the device's generic copy writes into.
//
#pragma once

#include <memory>

namespace visutwin::canvas
{
    class GraphicsDevice;
    class RenderTarget;
    class Texture;

    /**
     * A texture matching `source`'s colour (or depth) attachment, (re)creating `destination` on a
     * size or format change. Null `source` means the back buffer.
     */
    Texture* ensureGrabTexture(GraphicsDevice* device, RenderTarget* source,
        std::shared_ptr<Texture>& destination, bool depth, bool mipmaps,
        const char* name);
}

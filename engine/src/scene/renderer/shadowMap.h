// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2025
//
#pragma once
#include <memory>

#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Light;

    class ShadowMap
    {
    public:
        const std::vector<std::shared_ptr<RenderTarget>>& renderTargets() const { return _renderTargets; }

        Texture* shadowTexture() const { return _shadowTexture.get(); }

        // VSM only: the separable blur's ping-pong texture, the shadow texture's size and format.
        Texture* blurTempTexture() const { return _blurTempTexture.get(); }

        // VSM only: the horizontal blur's target (the vertical blur writes renderTargets()[0]).
        const std::shared_ptr<RenderTarget>& blurTempRenderTarget() const { return _blurTempRenderTarget; }

        static std::unique_ptr<ShadowMap> create(GraphicsDevice* device, Light* light);

        // Wraps the clustered LightTextureAtlas as the ShadowMap every atlased light shares,
        // its one target listed once per cube face; a face's rect is its render data's viewport.
        static std::shared_ptr<ShadowMap> createAtlas(
            const std::shared_ptr<Texture>& atlas,
            const std::shared_ptr<RenderTarget>& atlasTarget);

    private:
        // 1 for directional and spot, 6 for omni.
        std::vector<std::shared_ptr<RenderTarget>> _renderTargets;

        std::shared_ptr<Texture> _shadowTexture;

        std::shared_ptr<Texture> _blurTempTexture;
        std::shared_ptr<RenderTarget> _blurTempRenderTarget;
    };
}

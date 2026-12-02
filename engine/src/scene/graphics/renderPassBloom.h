// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#pragma once

#include <algorithm>
#include <vector>

#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class RenderPassDownsample;

    class RenderPassBloom : public RenderPass
    {
    public:
        RenderPassBloom(const std::shared_ptr<GraphicsDevice>& device, Texture* sourceTexture, PixelFormat format);
        ~RenderPassBloom() = default;

        void frameUpdate() override;
        void onDisable() override;

        Texture* bloomTexture() const { return _bloomTexture; }
        void setBlurLevel(const int value) { _blurLevel = std::max(value, 1); }

        // Soft-knee (half the threshold) high pass, in scene-referred units before exposure. 0 keeps
        // the whole scene and compiles no high pass.
        float threshold() const { return _threshold; }
        void setThreshold(const float value) { _threshold = std::max(value, 0.0f); }

        /// The texture the first downsample reads, when not the one the chain is sized from (TAA's
        /// alternating history); null reads that one.
        void setSourceTexture(Texture* value);

    private:
        void destroyRenderTargets(int startIndex = 0);
        void destroyRenderPasses();
        std::shared_ptr<RenderTarget> createRenderTarget(int index, std::shared_ptr<Texture>& outTexture) const;
        void createRenderTargets(int count);
        int calcMipLevels(uint32_t width, uint32_t height, int minSize) const;
        void createRenderPasses(int numPasses);

        Texture* _sourceTexture = nullptr;
        Texture* _readTexture = nullptr;
        RenderPassDownsample* _firstDownsample = nullptr;
        PixelFormat _textureFormat = PixelFormat::PIXELFORMAT_RGBA8;
        int _blurLevel = 16;
        float _threshold = 0.0f;
        // Null at threshold 0; fixed at creation.
        RenderPassDownsample* _prefilterPass = nullptr;
        bool _prefilterEnabled = false;
        std::shared_ptr<RenderTarget> _bloomRenderTarget;
        Texture* _bloomTexture = nullptr;
        std::vector<std::shared_ptr<RenderTarget>> _renderTargets;

        // RenderTarget stores only a raw Texture*: the textures are kept alive here.
        std::shared_ptr<Texture> _bloomColorTexture;
        std::vector<std::shared_ptr<Texture>> _ownedTextures;
    };
}

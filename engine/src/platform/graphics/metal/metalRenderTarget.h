// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.10.2025
//
#pragma once

#include "Metal/Metal.hpp"
#include "platform/graphics/renderTarget.h"

namespace visutwin::canvas
{
    class MetalGraphicsDevice;

    class ColorAttachment {
    public:
        MTL::PixelFormat pixelFormat = MTL::PixelFormatInvalid;

        MTL::Texture* texture = nullptr;

        MTL::Texture* multisampledBuffer = nullptr;
        // The multisampled buffer is the target's own texture (RenderTarget::multisampledTextures).
        bool multisampledBorrowed = false;
        // Memoryless: can be resolved but never stored.
        bool multisampledMemoryless = false;

        ColorAttachment() = default;
        ~ColorAttachment() = default;

        void destroy();
    };

    class DepthAttachment {
    public:
        MTL::PixelFormat pixelFormat = MTL::PixelFormatInvalid;

        bool hasStencil = false;

        MTL::Texture* depthTexture = nullptr;

        // depthTexture was allocated here and is owned.
        bool depthTextureInternal = false;

        MTL::Texture* multisampledDepthBuffer = nullptr;
        bool multisampledBorrowed = false;
        bool multisampledMemoryless = false;

        explicit DepthAttachment(MTL::PixelFormat format, bool hasStencil);

        ~DepthAttachment() = default;

        void destroy(MetalGraphicsDevice* device);
    };

    /// Metal render target: its colour and depth-stencil attachments.
    class MetalRenderTarget : public RenderTarget
    {
    public:
        explicit MetalRenderTarget(const RenderTargetOptions& options = {});

        virtual ~MetalRenderTarget();

        const std::vector<std::shared_ptr<ColorAttachment>>& colorAttachments() const { return _colorAttachments; }
        const std::shared_ptr<DepthAttachment>& depthAttachment() const { return _depthAttachment; }
        void ensureAttachments();

        /// The attachment formats and sample count, the render pipeline cache's key for this
        /// target. Cached until the framebuffers are rebuilt.
        uint32_t formatKey() const;

    private:
        void destroyFrameBuffers() override;
        void createFrameBuffers() override;

        std::vector<std::shared_ptr<ColorAttachment>> _colorAttachments;
        std::shared_ptr<DepthAttachment> _depthAttachment;

        mutable uint32_t _formatKey = 0;
        mutable bool _formatKeyValid = false;
    };
}

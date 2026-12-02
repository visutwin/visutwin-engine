// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.09.2025
//
#pragma once

#include <unordered_set>

#include "texture.h"

namespace visutwin::canvas
{
    struct RenderTargetOptions
    {
        GraphicsDevice* graphicsDevice = nullptr;

        Texture* colorBuffer = nullptr;

        std::vector<Texture*> colorBuffers;

        Texture* depthBuffer = nullptr;

        bool depth = false;

        /// The cubemap face, array LAYER or volume DEPTH SLICE rendered into (a volume slice is
        /// never multisampled).
        int face = 0;

        int samples = 1;

        bool stencil = false;

        /// Resolve a multisampled target at the end of each pass; off, the buffers hold nothing a
        /// pass rendered.
        bool autoResolve = true;
        /// The multisampled twins live within one pass (Metal: memoryless); a pass asking to store
        /// one is downgraded to a resolve with a warning.
        bool transientMultisample = false;

        /// Over MULTISAMPLED textures: the texture the colour hardware-resolves into after each
        /// pass. Without one the samples are only stored. Ignored over single-sampled colour.
        Texture* resolveBuffer = nullptr;
        /// Over a MULTISAMPLED depth texture: an R32F texture the renderer's resolve pass fills
        /// after each pass, by depthResolveMode.
        Texture* depthResolveBuffer = nullptr;
        DepthResolveMode depthResolveMode = DepthResolveMode::DEPTHRESOLVE_SAMPLE0;

        std::string name;

        int mipLevel = 0;

        // DEVIATION: no `origin` / `flipY`: row 0 is the TOP row on both backends, the only origin.
    };

    /// A rectangular rendering surface.
    class RenderTarget
    {
    public:
        explicit RenderTarget(const RenderTargetOptions& options = {});

        virtual ~RenderTarget();

        int width() const;

        int height() const;

        void resize(int width, int height);

        /// Rebuilds the attachments over the current textures, for a target sharing a texture
        /// another target resized (resize() would see no change).
        void refreshAttachments();

        Texture* colorBuffer() const { return _colorBuffer; }

        int samples() const { return _samples; }

        bool hasDepthBuffer() const { return _depthBuffer != nullptr; }
        bool hasDepth() const { return _depth; }

        int colorBufferCount() const { return _colorBuffers.size(); }

        bool hasMipmaps() const { return _mipmaps; }

        Texture* getColorBuffer(size_t index) const;

        bool hasStencil() const { return _stencil; }

        int mipLevel() const { return _mipLevel; }

        const std::string& name() const { return _name; }

        Texture* depthBuffer() const { return _depthBuffer; }
        /// The colour (or depth) buffers ARE multisampled textures: stored, the colour resolved
        /// only into resolveBuffer.
        bool multisampledTextures() const { return _multisampledTextures; }
        Texture* resolveBuffer() const { return _resolveBuffer; }
        Texture* depthResolveBuffer() const { return _depthResolveBuffer; }
        DepthResolveMode depthResolveMode() const { return _depthResolveMode; }
        /// The next resolve takes the new mode.
        void setDepthResolveMode(const DepthResolveMode mode) { _depthResolveMode = mode; }
        bool autoResolve() const { return _autoResolve; }
        bool transientMultisample() const { return _transientMultisample; }

        int face() const { return _face; }

        int key() const { return _id; }

    protected:
        /// Null once the device has been torn down (detachFromDevice).
        GraphicsDevice* device() const { return _device; }

        // Lowers the sample count when a backend could not create the multisampled surfaces;
        // everything downstream reads samples().
        void setSamples(const int value) { _samples = value > 1 ? value : 1; }

        void validateMrt();

        virtual void destroyFrameBuffers() = 0;
        virtual void createFrameBuffers() = 0;

    private:
        friend class GraphicsDevice;

        /// Called by the device during teardown: releases the attachments and forgets the device.
        /// The target stays destroyable; it then no longer resizes and reports size 0.
        void detachFromDevice();

        GraphicsDevice* _device;

        int _mipLevel;

        Texture* _colorBuffer = nullptr;

        std::vector<Texture*> _colorBuffers;

        Texture* _depthBuffer = nullptr;
        Texture* _resolveBuffer = nullptr;
        Texture* _depthResolveBuffer = nullptr;
        DepthResolveMode _depthResolveMode = DepthResolveMode::DEPTHRESOLVE_SAMPLE0;
        bool _multisampledTextures = false;

        int _samples = 1;

        bool _mipmaps = true;

        bool _stencil;

        std::string _name;

        int _id;

        bool _depth;

        int _face;

        bool _autoResolve;
        bool _transientMultisample = false;
    };
}

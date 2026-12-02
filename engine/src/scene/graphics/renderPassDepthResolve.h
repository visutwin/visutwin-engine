// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 31.10.2026
//
#pragma once

#include <memory>

#include "renderPassShaderQuad.h"

namespace visutwin::canvas
{
    class RenderTarget;
    class Texture;

    /**
     * Resolves a target's multisampled depth into its R32F depth resolve buffer by the target's
     * DepthResolveMode. Holds the source weakly; its own target is rebuilt when the buffer changes.
     */
    class RenderPassDepthResolve : public RenderPassShaderQuad
    {
    public:
        RenderPassDepthResolve(const std::shared_ptr<GraphicsDevice>& device,
            const std::shared_ptr<RenderTarget>& source);

        /// Null once that target is gone.
        std::shared_ptr<RenderTarget> source() const { return _source.lock(); }

        /// Retargets to the source's resolve buffer when it changed.
        void update();

        void prepareShaders() override;
        void execute() override;

    private:
        std::weak_ptr<RenderTarget> _source;
        Texture* _resolveTexture = nullptr;
        int _resolveWidth = 0;
        int _resolveHeight = 0;
    };
}

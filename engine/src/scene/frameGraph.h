// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <unordered_map>
#include <vector>

#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    // A single rendering frame as a sequence of render passes.
    class FrameGraph
    {
    public:
        void reset();

        void addRenderPass(const std::shared_ptr<RenderPass>& renderPass);

        // Raises stores, merges adjacent passes; its edits to a pass last one frame.
        void compile();

        void render(GraphicsDevice* device);

        /// Builds the frame's render pipelines without rendering (Engine::precompile).
        void precompile();

        const std::vector<std::shared_ptr<RenderPass>>& renderPasses() const { return _renderPasses; }

    private:
        std::vector<std::shared_ptr<RenderPass>> _renderPasses;

        // Each render target's previous pass, during compile().
        std::unordered_map<RenderTarget*, std::shared_ptr<RenderPass>> _renderTargetMap;
    };
}

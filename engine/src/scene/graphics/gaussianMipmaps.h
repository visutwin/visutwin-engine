// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.11.2026
//
// The Gaussian mipmap filter (MIPMAPFILTER_GAUSSIAN) for content rendered into a 2D texture:
// each level is rendered from the one above by `mipmap-gaussian` through a scratch texture of
// the format (a level cannot be sampled while it is the attachment). GaussianMipmapGenerator
// does it between device passes; RenderPassGaussianMipmaps as a frame-graph pass. AGENTS.md,
// Gaussian mipmaps.
//
#pragma once

#include <array>
#include <map>
#include <memory>
#include <vector>

#include "platform/graphics/constants.h"
#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class RenderPassShaderQuad;
    class RenderTarget;
    class Texture;

    class GaussianMipmapGenerator
    {
    public:
        explicit GaussianMipmapGenerator(const std::shared_ptr<GraphicsDevice>& device);
        ~GaussianMipmapGenerator();

        /// Renders every level below the top. Must run with no render pass open. Returns false (and does
        /// nothing) for a texture that is not a mipmapped 2D one asking for the filter.
        bool generate(Texture* texture);

        /// Creates the level targets ahead of generate(). An owner copying into a texture created empty
        /// calls this BEFORE the copy: the first target recreates its image, losing the copy.
        bool prepare(Texture* texture);

        /// Creates the shaders ahead of the first use (RenderPass::prepareShaders).
        void prepareShaders();

        /// Builds generate()'s pipelines without rendering (Engine::precompile).
        void precompile(Texture* texture);

    private:
        struct Scratch
        {
            std::shared_ptr<Texture> texture;
            // One target per level of the scratch texture.
            std::vector<std::shared_ptr<RenderTarget>> targets;
        };

        Scratch& scratchFor(const Texture* texture);
        std::shared_ptr<RenderTarget> levelTarget(Texture* texture, uint32_t level);

        class QuadPass;

        std::shared_ptr<GraphicsDevice> _device;
        std::unique_ptr<QuadPass> _blurPass;
        std::unique_ptr<QuadPass> _copyPass;
        std::map<PixelFormat, Scratch> _scratch;
        // Keyed by texture: an owner serves only textures it holds, so no pointer outlives its texture.
        struct LevelTargets
        {
            const Texture* texture = nullptr;
            uint32_t width = 0;
            uint32_t height = 0;
            std::vector<std::shared_ptr<RenderTarget>> targets;
        };
        std::vector<LevelTargets> _levelTargets;
    };

    /**
     * The generation of one texture as a frame-graph pass with no target of its own (never merges).
     */
    class RenderPassGaussianMipmaps : public RenderPass
    {
    public:
        RenderPassGaussianMipmaps(const std::shared_ptr<GraphicsDevice>& device,
            const std::weak_ptr<RenderTarget>& target);

        /// Null once that target is gone.
        std::shared_ptr<RenderTarget> target() const { return _target.lock(); }
        Texture* texture() const;

        void prepareShaders() override;
        void execute() override;
        void precompile() override;

    private:
        std::weak_ptr<RenderTarget> _target;
        GaussianMipmapGenerator _generator;
    };
}

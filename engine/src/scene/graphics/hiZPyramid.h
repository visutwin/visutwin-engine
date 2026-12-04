// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.11.2026
//
// The Hi-Z pyramid of a camera's scene depth: an RG32F mip chain of the nearest (r) and farthest
// (g) depth buffer values (layout with HiZMapHandle), for GPU occlusion culling. Levels are
// exact texel reductions, built in ONE compute dispatch (`hiz-pyramid-compute`) where the device
// writes single mip levels from compute (supportsComputeStorageLevels) and runs a dispatch
// alongside later render passes (not computeSerializesWithRenderPasses: MoltenVK), otherwise by quad passes
// (`hiz-pyramid`), each level k > 0 through a scratch texture. RenderPassHiZ
// runs it in the frame graph for a camera that asked (CameraComponent::requestHiZ) and
// publishes it to the camera's handle.
//
#pragma once

#include <memory>
#include <vector>

#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class Compute;
    class GraphicsDevice;
    class RenderTarget;
    class Texture;
    class VertexBuffer;
    struct HiZMapHandle;
    struct SceneDepthMapHandle;

    class HiZPyramidGenerator
    {
    public:
        explicit HiZPyramidGenerator(const std::shared_ptr<GraphicsDevice>& device);
        ~HiZPyramidGenerator();

        /// Builds from a depth texture or an R32F one holding depth in red, with no render pass open,
        /// inside a frame or offline scope. Reallocates on a size change. Null when unreadable.
        std::shared_ptr<Texture> generate(Texture* source);

        const std::shared_ptr<Texture>& pyramid() const { return _pyramid; }

        /// Creates the shaders ahead of the first use (RenderPass::prepareShaders).
        void prepareShaders();

        /// Level 0 is half the depth map (rounded down, at least 1), each level half the one above.
        static uint32_t levelSize(uint32_t depthSize, uint32_t level);

        /// How the chain is built: Auto (the default) takes the dispatch where the device can write
        /// levels from compute and does not serialize it with the passes after it.
        enum class Build { Auto, Compute, Quads };
        void setBuild(Build build) { _build = build; }
        /// Whether the last generate() used the compute dispatch.
        bool usedCompute() const { return _usedCompute; }

    private:
        bool allocate(uint32_t depthWidth, uint32_t depthHeight, bool compute);
        bool generateCompute(Texture* source);
        void prepareQuadShaders();
        void generateQuads(Texture* source, bool depth);

        class QuadPass;

        std::shared_ptr<GraphicsDevice> _device;
        std::unique_ptr<QuadPass> _depthPass;
        std::unique_ptr<QuadPass> _floatPass;
        std::unique_ptr<QuadPass> _reducePass;
        std::unique_ptr<QuadPass> _copyPass;
        std::shared_ptr<Texture> _pyramid;
        std::vector<std::shared_ptr<RenderTarget>> _levelTargets;
        std::shared_ptr<Texture> _scratch;
        std::shared_ptr<RenderTarget> _scratchTarget;
        uint32_t _depthWidth = 0;
        uint32_t _depthHeight = 0;
        bool _warnedSource = false;

        // The compute path: its kernel, the depth slot it reads the source through, the count of
        // finished workgroups and their level-4 texels.
        std::unique_ptr<Compute> _compute;
        std::shared_ptr<SceneDepthMapHandle> _sourceHandle;
        std::shared_ptr<VertexBuffer> _counter;
        std::shared_ptr<VertexBuffer> _tiles;
        Build _build = Build::Auto;
        bool _pyramidForCompute = false;
        bool _usedCompute = false;
    };

    /**
     * A camera's Hi-Z pyramid as a targetless frame-graph pass: builds from `depth` only when that
     * was rendered this frame, at most once a frame, and publishes to `hiZ`.
     */
    class RenderPassHiZ : public RenderPass
    {
    public:
        RenderPassHiZ(const std::shared_ptr<GraphicsDevice>& device, std::shared_ptr<SceneDepthMapHandle> depth,
            std::shared_ptr<HiZMapHandle> hiZ);

        void prepareShaders() override;
        void execute() override;

        const HiZPyramidGenerator& generator() const { return _generator; }

    private:
        std::shared_ptr<SceneDepthMapHandle> _depth;
        std::shared_ptr<HiZMapHandle> _hiZ;
        HiZPyramidGenerator _generator;
    };
}

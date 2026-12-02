// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
// The InstanceCuller of every backend: two Slang kernels (instance-cull-reset, instance-cull)
// over Compute, so a backend gets GPU culling by supporting compute and indirect draws.
//
#pragma once

#include <memory>

#include "platform/graphics/instanceCuller.h"

namespace visutwin::canvas
{
    class Compute;
    class GraphicsDevice;
    class Shader;

    class ComputeInstanceCuller final : public InstanceCuller
    {
    public:
        explicit ComputeInstanceCuller(GraphicsDevice* device);
        ~ComputeInstanceCuller() override;

        void reserve(uint32_t maxInstances) override;
        void cull(const std::shared_ptr<VertexBuffer>& input, const InstanceCullParams& params,
            const std::shared_ptr<HiZMapHandle>& hiZ = nullptr) override;
        [[nodiscard]] void* compactedNativeBuffer() const override;
        [[nodiscard]] void* indirectArgsNativeBuffer() const override;
        [[nodiscard]] uint32_t maxInstances() const override { return _maxInstances; }
        [[nodiscard]] uint32_t visibleCountReadback() const override;

    private:
        bool ensureKernels();

        GraphicsDevice* _device;
        std::shared_ptr<Shader> _resetShader;
        std::shared_ptr<Shader> _cullShader;
        // The occlusion variant is a Compute of its own: scene maps add a Vulkan descriptor set,
        // and the frustum-only cull stays as it was.
        std::shared_ptr<Shader> _occlusionShader;
        std::unique_ptr<Compute> _reset;
        std::unique_ptr<Compute> _cull;
        std::unique_ptr<Compute> _occlusionCull;
        std::shared_ptr<VertexBuffer> _args;     // 20-byte indexed-indirect arguments
        std::shared_ptr<VertexBuffer> _output;   // the visible instances, compacted
        uint32_t _maxInstances = 0;
        bool _unavailable = false;
    };
}

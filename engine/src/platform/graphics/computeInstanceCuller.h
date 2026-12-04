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
            const std::shared_ptr<HiZMapHandle>& hiZ = nullptr, bool recordRejected = false) override;
        void cullMulti(const std::shared_ptr<VertexBuffer>& input, const std::shared_ptr<VertexBuffer>& drawIds,
            const std::shared_ptr<VertexBuffer>& members, const MultiCullParams& params,
            const std::shared_ptr<HiZMapHandle>& hiZ = nullptr, bool recordRejected = false) override;
        void cullLate(const std::shared_ptr<VertexBuffer>& input, const InstanceCullParams& params,
            const std::shared_ptr<HiZMapHandle>& hiZ) override;
        void cullMultiLate(const std::shared_ptr<VertexBuffer>& input, const std::shared_ptr<VertexBuffer>& drawIds,
            const std::shared_ptr<VertexBuffer>& members, const MultiCullParams& params,
            const std::shared_ptr<HiZMapHandle>& hiZ) override;
        [[nodiscard]] void* compactedNativeBuffer() const override;
        [[nodiscard]] void* indirectArgsNativeBuffer() const override;
        [[nodiscard]] void* lateCompactedNativeBuffer() const override;
        [[nodiscard]] void* lateIndirectArgsNativeBuffer() const override;
        [[nodiscard]] uint32_t maxInstances() const override { return _maxInstances; }
        [[nodiscard]] uint32_t visibleCountReadback(uint32_t command = 0, bool late = false) const override;

    private:
        /// One program's kernels of one phase, bound to that phase's arguments and output.
        struct Kernel
        {
            std::shared_ptr<Shader> shader;
            std::unique_ptr<Compute> compute;
            bool late = false;
        };

        bool ensureKernels();
        bool ensureMultiKernels();
        /// The late phase's arguments and output, as large as the first phase's.
        bool ensureLateBuffers();
        /// Room for `commands` 20-byte commands in each phase's arguments.
        void reserveCommands(uint32_t commands);
        /// Binds every kernel's arguments, output and rejected flags (after any of them changed).
        void bindBuffers();
        Kernel makeKernel(const char* program, const char* variant, const char* name, bool late);

        GraphicsDevice* _device;
        // The occlusion variants are Computes of their own: scene maps add a Vulkan descriptor
        // set, and the frustum-only cull stays as it was.
        Kernel _reset, _cull, _occlusionCull, _occlusionFirstCull, _lateReset, _lateCull;
        Kernel _multiReset, _multiCull, _multiOcclusionCull, _multiOcclusionFirstCull, _multiLateReset,
            _multiLateCull;
        bool _multiReady = false;
        std::shared_ptr<VertexBuffer> _args;       // 20-byte indexed-indirect arguments, one per command
        std::shared_ptr<VertexBuffer> _lateArgs;
        uint32_t _commandCapacity = 0;
        std::shared_ptr<VertexBuffer> _output;     // the visible instances, compacted
        std::shared_ptr<VertexBuffer> _lateOutput;
        std::shared_ptr<VertexBuffer> _rejected;   // a uint per instance (vtinstancecull)
        uint32_t _maxInstances = 0;
        bool _unavailable = false;
    };
}

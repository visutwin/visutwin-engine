// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
#include "computeInstanceCuller.h"

#include <spdlog/spdlog.h>

#include "platform/graphics/compute.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/shader.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/shader-lib/slangShaders.h"

namespace visutwin::canvas
{
    namespace
    {
        constexpr int kInstanceSize = 80;    // InstanceData: model matrix + colour
        constexpr int kDrawArgsSize = 20;    // indexed-indirect arguments


        std::shared_ptr<VertexBuffer> zeroedBuffer(GraphicsDevice* device, const int stride, const int count)
        {
            auto format = std::make_shared<VertexFormat>(stride, true, false);
            VertexBufferOptions options;
            options.data.assign(static_cast<size_t>(stride) * static_cast<size_t>(count), 0);
            return device->createVertexBuffer(format, count, options);
        }
    }

    ComputeInstanceCuller::ComputeInstanceCuller(GraphicsDevice* device) : _device(device) {}

    ComputeInstanceCuller::~ComputeInstanceCuller() = default;

    bool ComputeInstanceCuller::ensureKernels()
    {
        if (_reset && _cull && _occlusionCull) {
            return true;
        }
        if (_unavailable || !_device || !_device->supportsCompute()) {
            _unavailable = true;
            return false;
        }
        // One shader per kernel per device, shared by every culler.
        _resetShader = getOrCreateSlangShader(_device, "instance-cull-reset");
        _cullShader = getOrCreateSlangShader(_device, "instance-cull", "frustum");
        _occlusionShader = getOrCreateSlangShader(_device, "instance-cull", "occlusion");
        _args = zeroedBuffer(_device, kDrawArgsSize, 1);
        _commandCapacity = _args ? 1u : 0u;
        if (!_resetShader || !_cullShader || !_occlusionShader || !_args) {
            spdlog::error("[InstanceCuller] GPU culling unavailable: kernels or buffers could not be created");
            _unavailable = true;
            return false;
        }
        _reset = std::make_unique<Compute>(_device, _resetShader, "InstanceCullReset");
        _reset->setParameter("args", _args);
        _reset->setupDispatch(1u, 1u, 1u);
        _cull = std::make_unique<Compute>(_device, _cullShader, "InstanceCull");
        _cull->setParameter("args", _args);
        _occlusionCull = std::make_unique<Compute>(_device, _occlusionShader, "InstanceCullOcclusion");
        _occlusionCull->setParameter("args", _args);
        return true;
    }

    bool ComputeInstanceCuller::ensureMultiKernels()
    {
        if (_multiReset && _multiCull && _multiOcclusionCull) {
            return true;
        }
        if (!ensureKernels()) {
            return false;
        }
        _multiResetShader = getOrCreateSlangShader(_device, "instance-cull-multi-reset");
        _multiCullShader = getOrCreateSlangShader(_device, "instance-cull-multi", "frustum");
        _multiOcclusionShader = getOrCreateSlangShader(_device, "instance-cull-multi", "occlusion");
        if (!_multiResetShader || !_multiCullShader || !_multiOcclusionShader) {
            spdlog::error("[InstanceCuller] multi-mesh GPU culling unavailable: kernels could not be created");
            return false;
        }
        _multiReset = std::make_unique<Compute>(_device, _multiResetShader, "InstanceCullMultiReset");
        _multiCull = std::make_unique<Compute>(_device, _multiCullShader, "InstanceCullMulti");
        _multiOcclusionCull = std::make_unique<Compute>(_device, _multiOcclusionShader, "InstanceCullMultiOcclusion");
        for (Compute* compute : {_multiReset.get(), _multiCull.get(), _multiOcclusionCull.get()}) {
            compute->setParameter("args", _args);
            if (_output) {
                compute->setParameter("output", _output);
            }
        }
        return true;
    }

    void ComputeInstanceCuller::reserveCommands(const uint32_t commands)
    {
        if (!_args || commands <= _commandCapacity) {
            return;
        }
        _args = zeroedBuffer(_device, kDrawArgsSize, static_cast<int>(commands));
        _commandCapacity = _args ? commands : 0u;
        for (Compute* compute : {_reset.get(), _cull.get(), _occlusionCull.get(), _multiReset.get(),
                 _multiCull.get(), _multiOcclusionCull.get()}) {
            if (compute) {
                compute->setParameter("args", _args);
            }
        }
    }

    void ComputeInstanceCuller::reserve(const uint32_t maxInstances)
    {
        if (!ensureKernels() || (_output && maxInstances <= _maxInstances)) {
            return;
        }
        _output = zeroedBuffer(_device, kInstanceSize, static_cast<int>(std::max(maxInstances, 1u)));
        _maxInstances = _output ? std::max(maxInstances, 1u) : 0u;
        // A new allocation is a new buffer to bind.
        for (Compute* compute : {_reset.get(), _cull.get(), _occlusionCull.get(), _multiReset.get(),
                 _multiCull.get(), _multiOcclusionCull.get()}) {
            if (compute) {
                compute->setParameter("output", _output);
            }
        }
    }

    void ComputeInstanceCuller::cull(const std::shared_ptr<VertexBuffer>& input, const InstanceCullParams& params,
        const std::shared_ptr<HiZMapHandle>& hiZ)
    {
        if (!input || params.instanceCount == 0) {
            return;
        }
        reserve(params.instanceCount);
        if (!_output) {
            return;
        }
        // Occlusion only with a pyramid; the handle is read when the dispatch is recorded.
        const bool occlusion = hiZ && params.occlusion[0] != 0.0f;
        Compute* cull = occlusion ? _occlusionCull.get() : _cull.get();
        if (occlusion) {
            _occlusionCull->setHiZMap(hiZ);
        }
        // A thread per instance.
        cull->setupDispatchThreads(params.instanceCount);
        InstanceCullParams block = params;
        block.dispatchRowThreads = cull->dispatchRowThreads();
        if (!occlusion) {
            block.occlusion[0] = 0.0f;
        }
        for (Compute* compute : {_reset.get(), cull}) {
            compute->setParameter("input", input);
            compute->setUniformBlock(&block, sizeof(block));
        }
        _device->computeDispatch({_reset.get(), cull}, "instance-cull");
    }

    void ComputeInstanceCuller::cullMulti(const std::shared_ptr<VertexBuffer>& input,
        const std::shared_ptr<VertexBuffer>& drawIds, const std::shared_ptr<VertexBuffer>& members,
        const MultiCullParams& params, const std::shared_ptr<HiZMapHandle>& hiZ)
    {
        const uint32_t instances = params.counts[0];
        const uint32_t memberCount = params.counts[1];
        if (!input || !drawIds || !members || instances == 0 || memberCount == 0 || !ensureMultiKernels()) {
            return;
        }
        reserve(instances);
        reserveCommands(memberCount);
        if (!_output || !_args) {
            return;
        }
        const bool occlusion = hiZ && params.occlusion[0] != 0.0f;
        Compute* cull = occlusion ? _multiOcclusionCull.get() : _multiCull.get();
        if (occlusion) {
            cull->setHiZMap(hiZ);
        }
        // A thread per member, then a thread per instance; each kernel's block carries its own
        // row width.
        _multiReset->setupDispatchThreads(memberCount);
        cull->setupDispatchThreads(instances);
        MultiCullParams resetBlock = params;
        resetBlock.counts[2] = _multiReset->dispatchRowThreads();
        MultiCullParams cullBlock = params;
        cullBlock.counts[2] = cull->dispatchRowThreads();
        if (!occlusion) {
            cullBlock.occlusion[0] = 0.0f;
        }
        for (Compute* compute : {_multiReset.get(), cull}) {
            compute->setParameter("input", input);
            compute->setParameter("drawIds", drawIds);
            compute->setParameter("members", members);
        }
        _multiReset->setUniformBlock(&resetBlock, sizeof(resetBlock));
        cull->setUniformBlock(&cullBlock, sizeof(cullBlock));
        _device->computeDispatch({_multiReset.get(), cull}, "instance-cull-multi");
    }

    void* ComputeInstanceCuller::compactedNativeBuffer() const
    {
        return _output ? _output->nativeBuffer() : nullptr;
    }

    void* ComputeInstanceCuller::indirectArgsNativeBuffer() const
    {
        return _args ? _args->nativeBuffer() : nullptr;
    }

    uint32_t ComputeInstanceCuller::visibleCountReadback(const uint32_t command) const
    {
        uint32_t count = 0;
        if (!_args || command >= _commandCapacity ||
            !_args->read(static_cast<size_t>(command) * kDrawArgsSize + sizeof(uint32_t), sizeof(count), &count)) {
            return 0;
        }
        return count;
    }
}

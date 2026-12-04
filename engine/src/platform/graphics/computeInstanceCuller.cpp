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

    ComputeInstanceCuller::Kernel ComputeInstanceCuller::makeKernel(const char* program, const char* variant,
        const char* name, const bool late)
    {
        Kernel kernel;
        kernel.late = late;
        // One shader per kernel per device, shared by every culler.
        kernel.shader = getOrCreateSlangShader(_device, program, variant);
        if (kernel.shader) {
            kernel.compute = std::make_unique<Compute>(_device, kernel.shader, name);
        }
        return kernel;
    }

    bool ComputeInstanceCuller::ensureKernels()
    {
        if (_reset.compute) {
            return true;
        }
        if (_unavailable || !_device || !_device->supportsCompute()) {
            _unavailable = true;
            return false;
        }
        _reset = makeKernel("instance-cull-reset", "", "InstanceCullReset", false);
        _cull = makeKernel("instance-cull", "frustum", "InstanceCull", false);
        _occlusionCull = makeKernel("instance-cull", "occlusion", "InstanceCullOcclusion", false);
        _occlusionFirstCull = makeKernel("instance-cull", "occlusion-first", "InstanceCullOcclusionFirst", false);
        _lateReset = makeKernel("instance-cull-reset", "", "InstanceCullLateReset", true);
        _lateCull = makeKernel("instance-cull", "late", "InstanceCullLate", true);
        _args = zeroedBuffer(_device, kDrawArgsSize, 1);
        _commandCapacity = _args ? 1u : 0u;
        for (const Kernel* kernel : {&_reset, &_cull, &_occlusionCull, &_occlusionFirstCull, &_lateReset, &_lateCull}) {
            if (!kernel->compute) {
                _reset = {};
                _args.reset();
                spdlog::error("[InstanceCuller] GPU culling unavailable: kernels or buffers could not be created");
                _unavailable = true;
                return false;
            }
        }
        if (!_args) {
            _reset = {};
            spdlog::error("[InstanceCuller] GPU culling unavailable: kernels or buffers could not be created");
            _unavailable = true;
            return false;
        }
        _reset.compute->setupDispatch(1u, 1u, 1u);
        _lateReset.compute->setupDispatch(1u, 1u, 1u);
        bindBuffers();
        return true;
    }

    bool ComputeInstanceCuller::ensureMultiKernels()
    {
        if (_multiReady) {
            return true;
        }
        if (!ensureKernels()) {
            return false;
        }
        _multiReset = makeKernel("instance-cull-multi-reset", "", "InstanceCullMultiReset", false);
        _multiCull = makeKernel("instance-cull-multi", "frustum", "InstanceCullMulti", false);
        _multiOcclusionCull = makeKernel("instance-cull-multi", "occlusion", "InstanceCullMultiOcclusion", false);
        _multiOcclusionFirstCull = makeKernel("instance-cull-multi", "occlusion-first",
            "InstanceCullMultiOcclusionFirst", false);
        _multiLateReset = makeKernel("instance-cull-multi-reset", "", "InstanceCullMultiLateReset", true);
        _multiLateCull = makeKernel("instance-cull-multi", "late", "InstanceCullMultiLate", true);
        for (const Kernel* kernel : {&_multiReset, &_multiCull, &_multiOcclusionCull, &_multiOcclusionFirstCull,
                 &_multiLateReset, &_multiLateCull}) {
            if (!kernel->compute) {
                spdlog::error("[InstanceCuller] multi-mesh GPU culling unavailable: kernels could not be created");
                return false;
            }
        }
        _multiReady = true;
        bindBuffers();
        return true;
    }

    bool ComputeInstanceCuller::ensureLateBuffers()
    {
        if (!_lateArgs && _commandCapacity > 0) {
            _lateArgs = zeroedBuffer(_device, kDrawArgsSize, static_cast<int>(_commandCapacity));
        }
        if (!_lateOutput && _maxInstances > 0) {
            _lateOutput = zeroedBuffer(_device, kInstanceSize, static_cast<int>(_maxInstances));
        }
        bindBuffers();
        return _lateArgs && _lateOutput;
    }

    void ComputeInstanceCuller::bindBuffers()
    {
        for (const Kernel* kernel : {&_reset, &_cull, &_occlusionCull, &_occlusionFirstCull, &_lateReset, &_lateCull,
                 &_multiReset, &_multiCull, &_multiOcclusionCull, &_multiOcclusionFirstCull, &_multiLateReset,
                 &_multiLateCull}) {
            if (!kernel->compute) {
                continue;
            }
            // Every kernel binds every buffer, so the uniform block keeps its place in the name order.
            const auto& args = kernel->late ? _lateArgs : _args;
            const auto& output = kernel->late ? _lateOutput : _output;
            if (args) {
                kernel->compute->setParameter("args", args);
            }
            if (output) {
                kernel->compute->setParameter("output", output);
            }
            if (_rejected) {
                kernel->compute->setParameter("rejected", _rejected);
            }
        }
    }

    void ComputeInstanceCuller::reserveCommands(const uint32_t commands)
    {
        if (!_args || commands <= _commandCapacity) {
            return;
        }
        _args = zeroedBuffer(_device, kDrawArgsSize, static_cast<int>(commands));
        _commandCapacity = _args ? commands : 0u;
        if (_lateArgs) {
            _lateArgs = zeroedBuffer(_device, kDrawArgsSize, static_cast<int>(std::max(commands, 1u)));
        }
        bindBuffers();
    }

    void ComputeInstanceCuller::reserve(const uint32_t maxInstances)
    {
        if (!ensureKernels() || (_output && maxInstances <= _maxInstances)) {
            return;
        }
        const int count = static_cast<int>(std::max(maxInstances, 1u));
        _output = zeroedBuffer(_device, kInstanceSize, count);
        _rejected = zeroedBuffer(_device, sizeof(uint32_t), count);
        _maxInstances = _output && _rejected ? static_cast<uint32_t>(count) : 0u;
        if (_lateOutput) {
            _lateOutput = zeroedBuffer(_device, kInstanceSize, count);
        }
        // A new allocation is a new buffer to bind.
        bindBuffers();
    }

    void ComputeInstanceCuller::cull(const std::shared_ptr<VertexBuffer>& input, const InstanceCullParams& params,
        const std::shared_ptr<HiZMapHandle>& hiZ, const bool recordRejected)
    {
        if (!input || params.instanceCount == 0) {
            return;
        }
        reserve(params.instanceCount);
        if (!_output || !_rejected) {
            return;
        }
        // Occlusion only with a pyramid; the handle is read when the dispatch is recorded.
        const bool occlusion = hiZ && params.occlusion[0] != 0.0f;
        Compute* cull = !occlusion ? _cull.compute.get()
            : recordRejected ? _occlusionFirstCull.compute.get() : _occlusionCull.compute.get();
        if (occlusion) {
            cull->setHiZMap(hiZ);
        }
        // A thread per instance.
        cull->setupDispatchThreads(params.instanceCount);
        InstanceCullParams block = params;
        block.dispatchRowThreads = cull->dispatchRowThreads();
        if (!occlusion) {
            block.occlusion[0] = 0.0f;
        }
        for (Compute* compute : {_reset.compute.get(), cull}) {
            compute->setParameter("input", input);
            compute->setUniformBlock(&block, sizeof(block));
        }
        _device->computeDispatch({_reset.compute.get(), cull}, "instance-cull");
    }

    void ComputeInstanceCuller::cullLate(const std::shared_ptr<VertexBuffer>& input, const InstanceCullParams& params,
        const std::shared_ptr<HiZMapHandle>& hiZ)
    {
        if (!input || !hiZ || params.instanceCount == 0 || params.instanceCount > _maxInstances ||
            !ensureKernels() || !ensureLateBuffers()) {
            return;
        }
        Compute* cull = _lateCull.compute.get();
        cull->setHiZMap(hiZ);
        cull->setupDispatchThreads(params.instanceCount);
        InstanceCullParams block = params;
        block.dispatchRowThreads = cull->dispatchRowThreads();
        for (Compute* compute : {_lateReset.compute.get(), cull}) {
            compute->setParameter("input", input);
            compute->setUniformBlock(&block, sizeof(block));
        }
        _device->computeDispatch({_lateReset.compute.get(), cull}, "instance-cull-late");
    }

    void ComputeInstanceCuller::cullMulti(const std::shared_ptr<VertexBuffer>& input,
        const std::shared_ptr<VertexBuffer>& drawIds, const std::shared_ptr<VertexBuffer>& members,
        const MultiCullParams& params, const std::shared_ptr<HiZMapHandle>& hiZ, const bool recordRejected)
    {
        const uint32_t instances = params.counts[0];
        const uint32_t memberCount = params.counts[1];
        if (!input || !drawIds || !members || instances == 0 || memberCount == 0 || !ensureMultiKernels()) {
            return;
        }
        reserve(instances);
        reserveCommands(memberCount);
        if (!_output || !_args || !_rejected) {
            return;
        }
        const bool occlusion = hiZ && params.occlusion[0] != 0.0f;
        Compute* cull = !occlusion ? _multiCull.compute.get()
            : recordRejected ? _multiOcclusionFirstCull.compute.get() : _multiOcclusionCull.compute.get();
        Compute* reset = _multiReset.compute.get();
        if (occlusion) {
            cull->setHiZMap(hiZ);
        }
        // A thread per member, then a thread per instance; each kernel's block carries its own
        // row width.
        reset->setupDispatchThreads(memberCount);
        cull->setupDispatchThreads(instances);
        MultiCullParams resetBlock = params;
        resetBlock.counts[2] = reset->dispatchRowThreads();
        MultiCullParams cullBlock = params;
        cullBlock.counts[2] = cull->dispatchRowThreads();
        if (!occlusion) {
            cullBlock.occlusion[0] = 0.0f;
        }
        for (Compute* compute : {reset, cull}) {
            compute->setParameter("input", input);
            compute->setParameter("drawIds", drawIds);
            compute->setParameter("members", members);
        }
        reset->setUniformBlock(&resetBlock, sizeof(resetBlock));
        cull->setUniformBlock(&cullBlock, sizeof(cullBlock));
        _device->computeDispatch({reset, cull}, "instance-cull-multi");
    }

    void ComputeInstanceCuller::cullMultiLate(const std::shared_ptr<VertexBuffer>& input,
        const std::shared_ptr<VertexBuffer>& drawIds, const std::shared_ptr<VertexBuffer>& members,
        const MultiCullParams& params, const std::shared_ptr<HiZMapHandle>& hiZ)
    {
        const uint32_t instances = params.counts[0];
        const uint32_t memberCount = params.counts[1];
        if (!input || !drawIds || !members || !hiZ || instances == 0 || memberCount == 0 ||
            instances > _maxInstances || memberCount > _commandCapacity || !ensureMultiKernels() ||
            !ensureLateBuffers()) {
            return;
        }
        Compute* reset = _multiLateReset.compute.get();
        Compute* cull = _multiLateCull.compute.get();
        cull->setHiZMap(hiZ);
        reset->setupDispatchThreads(memberCount);
        cull->setupDispatchThreads(instances);
        MultiCullParams resetBlock = params;
        resetBlock.counts[2] = reset->dispatchRowThreads();
        MultiCullParams cullBlock = params;
        cullBlock.counts[2] = cull->dispatchRowThreads();
        for (Compute* compute : {reset, cull}) {
            compute->setParameter("input", input);
            compute->setParameter("drawIds", drawIds);
            compute->setParameter("members", members);
        }
        reset->setUniformBlock(&resetBlock, sizeof(resetBlock));
        cull->setUniformBlock(&cullBlock, sizeof(cullBlock));
        _device->computeDispatch({reset, cull}, "instance-cull-multi-late");
    }

    void* ComputeInstanceCuller::compactedNativeBuffer() const
    {
        return _output ? _output->nativeBuffer() : nullptr;
    }

    void* ComputeInstanceCuller::indirectArgsNativeBuffer() const
    {
        return _args ? _args->nativeBuffer() : nullptr;
    }

    void* ComputeInstanceCuller::lateCompactedNativeBuffer() const
    {
        return _lateOutput ? _lateOutput->nativeBuffer() : nullptr;
    }

    void* ComputeInstanceCuller::lateIndirectArgsNativeBuffer() const
    {
        return _lateArgs ? _lateArgs->nativeBuffer() : nullptr;
    }

    uint32_t ComputeInstanceCuller::visibleCountReadback(const uint32_t command, const bool late) const
    {
        const auto& args = late ? _lateArgs : _args;
        uint32_t count = 0;
        if (!args || command >= _commandCapacity ||
            !args->read(static_cast<size_t>(command) * kDrawArgsSize + sizeof(uint32_t), sizeof(count), &count)) {
            return 0;
        }
        return count;
    }
}

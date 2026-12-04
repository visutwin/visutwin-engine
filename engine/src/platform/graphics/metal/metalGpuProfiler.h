// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <Metal/Metal.hpp>

#include "platform/graphics/gpuProfiler.h"

namespace visutwin::canvas::gpu
{
    /**
     * Metal GPU pass profiler: stage-boundary timestamps (start of vertex to end of fragment)
     * on every render pass, and start to end of every compute pass a frame encodes, resolved
     * when the frame slot comes round again (NUM_SLOTS frames).
     */
    class MetalGpuProfiler final : public GpuProfiler
    {
    public:
        /** Returns nullptr when the device lacks timestamp counter support. */
        static std::shared_ptr<MetalGpuProfiler> create(MTL::Device* device);

        ~MetalGpuProfiler() override;

        /// Starts the frame of the given device render version, resolving the slot it reuses.
        void beginFrame(int renderVersion);

        void attachToRenderPass(MTL::RenderPassDescriptor* passDescriptor, const std::string& name);

        /// The compute twin: samples at the encoder's start and end.
        void attachToComputePass(MTL::ComputePassDescriptor* passDescriptor, const std::string& name);

    private:
        explicit MetalGpuProfiler(MTL::Device* device);
        bool init();
        void resolveSlot(int slot);

        static constexpr int NUM_SLOTS = 3;
        static constexpr int MAX_PASSES = 64;        // per frame
        static constexpr int SAMPLES_PER_PASS = 2;

        struct FrameSlot
        {
            MTL::CounterSampleBuffer* sampleBuffer = nullptr;
            std::vector<std::string> passNames;
            int passCount = 0;
            int renderVersion = -1;
        };

        MTL::Device* _device;
        std::array<FrameSlot, NUM_SLOTS> _slots;
        int _currentSlot = 0;
        uint64_t _frameIndex = 0;

        MTL::Timestamp _baseCpuTimestamp = 0;
        MTL::Timestamp _baseGpuTimestamp = 0;
    };
}

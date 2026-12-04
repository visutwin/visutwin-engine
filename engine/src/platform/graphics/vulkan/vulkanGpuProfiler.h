// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.08.2026
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

#include "platform/graphics/gpuProfiler.h"

namespace visutwin::canvas::gpu
{
    /**
     * GPU pass profiler: a timestamp on either side of every render pass and of every call's
     * compute dispatches recorded into the frame, resolved two frames later so reading never
     * stalls.
     *
     * Unlike Metal's stage-boundary samples, the bracket is outside the rendering pair and
     * includes the pass's load and store work, so small per-pass differences are expected.
     *
     * create() returns null when the queue family has no timestamp bits.
     */
    class VulkanGpuProfiler final : public GpuProfiler
    {
    public:
        /** Returns nullptr when the device/queue lacks timestamp support. */
        static std::shared_ptr<VulkanGpuProfiler> create(VkDevice device,
            VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex);

        ~VulkanGpuProfiler() override;

        /// Starts a frame, resolving the one from two frames ago. `cmd` must be recording: the
        /// pool reset precedes this frame's writes.
        void beginFrame(VkCommandBuffer cmd, int renderVersion);

        /** Record the opening timestamp for one pass. Call before vkCmdBeginRendering. */
        void beginPass(VkCommandBuffer cmd, const std::string& name);

        /** Record the closing timestamp. Call after vkCmdEndRendering. */
        void endPass(VkCommandBuffer cmd);

    private:
        VulkanGpuProfiler(VkDevice device, float timestampPeriod);
        bool init();
        void resolveSlot(int slot);

        static constexpr int NUM_SLOTS = 3;          // frames in flight + resolve lag
        static constexpr int MAX_PASSES = 64;        // per frame
        static constexpr int SAMPLES_PER_PASS = 2;   // start + end

        struct FrameSlot
        {
            VkQueryPool queryPool = VK_NULL_HANDLE;
            std::vector<std::string> passNames;
            int passCount = 0;
            int renderVersion = -1;
            bool submitted = false;
        };

        VkDevice _device = VK_NULL_HANDLE;
        float _timestampPeriod = 1.0f;               // nanoseconds per tick
        std::array<FrameSlot, NUM_SLOTS> _slots;
        int _currentSlot = 0;
        uint64_t _frameIndex = 0;
        // The open pass's index, -1 when none.
        int _openPass = -1;
    };
}

#endif // VISUTWIN_HAS_VULKAN

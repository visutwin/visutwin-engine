// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.06.2026
//
// Host-visible ring for per-draw and per-pass uniforms: one mapped buffer with a region per
// frame in flight, each a bump allocator whose offsets are bound as dynamic offsets.
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <spdlog/spdlog.h>
#include "core/math/scalar.h"
#include "platform/graphics/frameCounters.h"

namespace visutwin::canvas
{
    class VulkanUniformRingBuffer
    {
    public:
        VulkanUniformRingBuffer(VmaAllocator allocator, uint32_t framesInFlight,
            VkDeviceSize regionSize, VkDeviceSize offsetAlignment)
            : _allocator(allocator)
            , _framesInFlight(framesInFlight)
            , _alignment(offsetAlignment > 0 ? offsetAlignment : 1)
        {
            createBuffer(alignUp(regionSize, _alignment));
        }

        /**
         * Reallocates to fit the previous frame's demand; false when nothing changed. The
         * caller idles the device first and rewrites the descriptor sets naming the buffer
         * after (VulkanGraphicsDevice::growUniformRingIfNeeded).
         */
        bool growIfNeeded()
        {
            if (_requestedBytes <= _regionSize) {
                return false;
            }
            const VkDeviceSize wanted = alignUp(
                std::max(_requestedBytes, _regionSize * 2), _alignment);
            const VkDeviceSize previous = _regionSize;
            createBuffer(wanted);
            spdlog::warn("VulkanUniformRingBuffer: {} bytes requested but only {} fit; the "
                         "draws past that point were skipped for that frame. Grown to {} "
                         "({} MB); the next frame is correct.",
                         _requestedBytes, previous, _regionSize, _totalSize / (1024 * 1024));
            _requestedBytes = 0;
            ++_growths;
            return true;
        }

    private:
        void createBuffer(const VkDeviceSize regionSize)
        {
            if (_buffer != VK_NULL_HANDLE) {
                vmaDestroyBuffer(_allocator, _buffer, _allocation);
                _buffer = VK_NULL_HANDLE;
                _allocation = VK_NULL_HANDLE;
                _mapped = nullptr;
            }
            _regionSize = regionSize;
            _totalSize = _regionSize * _framesInFlight;

            VkBufferCreateInfo bufInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bufInfo.size = _totalSize;
            // Palettes share the ring, read as storage buffers.
            bufInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;

            VmaAllocationCreateInfo allocInfo{};
            allocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
            allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

            VmaAllocationInfo info{};
            const VkResult result =
                vmaCreateBuffer(_allocator, &bufInfo, &allocInfo, &_buffer, &_allocation, &info);
            if (result != VK_SUCCESS || info.pMappedData == nullptr) {
                if (_buffer != VK_NULL_HANDLE) {
                    vmaDestroyBuffer(_allocator, _buffer, _allocation);
                    _buffer = VK_NULL_HANDLE;
                    _allocation = VK_NULL_HANDLE;
                }
                throw std::runtime_error(
                    "VulkanUniformRingBuffer: failed to create mapped uniform buffer");
            }
            _mapped = static_cast<uint8_t*>(info.pMappedData);
        }

    public:
        ~VulkanUniformRingBuffer()
        {
            if (_allocator != VK_NULL_HANDLE && _buffer != VK_NULL_HANDLE) {
                vmaDestroyBuffer(_allocator, _buffer, _allocation);
            }
        }

        VulkanUniformRingBuffer(const VulkanUniformRingBuffer&) = delete;
        VulkanUniformRingBuffer& operator=(const VulkanUniformRingBuffer&) = delete;

        // The caller has waited on this frame index's fence.
        void beginFrame(uint32_t frameIndex)
        {
            _frameIndex = frameIndex % _framesInFlight;
            _cursor = 0;
            _requestedBytes = 0;
            _overflowed = false;
        }

        // The absolute offset of the copy, for a dynamic offset. On failure the caller skips
        // the draw rather than alias another allocation.
        [[nodiscard]] std::optional<uint32_t> allocate(
            const void* data, VkDeviceSize size)
        {
            if (data == nullptr || size == 0 ||
                size > std::numeric_limits<VkDeviceSize>::max() - (_alignment - 1)) {
                return std::nullopt;
            }
            const VkDeviceSize aligned = alignUp(size, _alignment);
            // Counted whether or not it fits: growth follows the demand.
            _requestedBytes += aligned;
            _peakRequestedBytes = std::max(_peakRequestedBytes, _requestedBytes);
            if (aligned > _regionSize || _cursor > _regionSize - aligned) {
                if (!_overflowed) {
                    _overflowed = true;
                    ++_overflowFrames;
                }
                return std::nullopt;
            }
            const VkDeviceSize offset = _frameIndex * _regionSize + _cursor;
            if (offset > std::numeric_limits<uint32_t>::max()) {
                return std::nullopt;
            }
            std::memcpy(_mapped + offset, data, size);
            _cursor += aligned;
            // Needed on non-coherent heaps.
            if (vmaFlushAllocation(_allocator, _allocation, offset, size) !=
                VK_SUCCESS) {
                return std::nullopt;
            }
            return static_cast<uint32_t>(offset);
        }

        /// True when the last frame asked for more than one region holds.
        [[nodiscard]] bool wantsGrowth() const { return _requestedBytes > _regionSize; }

        [[nodiscard]] VkBuffer buffer() const { return _buffer; }
        /// Bytes allocated, every frame region included (DeviceVRAM::ub).
        [[nodiscard]] VkDeviceSize totalSize() const { return _totalSize; }
        [[nodiscard]] VkDeviceSize usedBytes() const { return _cursor; }
        [[nodiscard]] VkDeviceSize capacityPerFrame() const { return _regionSize; }

        [[nodiscard]] UniformRingStats stats() const
        {
            return {_regionSize, _requestedBytes, _peakRequestedBytes, _growths, _overflowFrames};
        }

    private:
        VkDeviceSize _requestedBytes = 0;
        VkDeviceSize _peakRequestedBytes = 0;
        uint32_t _growths = 0;
        uint32_t _overflowFrames = 0;
        bool _overflowed = false;   // this frame

        VmaAllocator _allocator = VK_NULL_HANDLE;
        VkBuffer _buffer = VK_NULL_HANDLE;
        VmaAllocation _allocation = VK_NULL_HANDLE;
        uint8_t* _mapped = nullptr;

        uint32_t _framesInFlight = 1;
        VkDeviceSize _alignment = 1;
        VkDeviceSize _regionSize = 0;
        VkDeviceSize _totalSize = 0;

        uint32_t _frameIndex = 0;
        VkDeviceSize _cursor = 0;
    };
}

#endif // VISUTWIN_HAS_VULKAN

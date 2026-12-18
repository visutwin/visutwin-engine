// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.06.2026
//
// Host-visible ring for per-draw and per-pass uniforms: one mapped buffer with a region per
// frame in flight, each a bump allocator whose offsets are bound as dynamic offsets. A frame
// that fills its region spills: the ring moves to a larger buffer holding the same bytes at
// the same offsets plus an extension the rest of the frame allocates from.
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>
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
        /// `tailReserve`: the widest range a dynamic descriptor binds at an offset, kept free
        /// after the last allocatable byte so offset + range stays inside the buffer.
        VulkanUniformRingBuffer(VmaAllocator allocator, uint32_t framesInFlight,
            VkDeviceSize regionSize, VkDeviceSize offsetAlignment, VkDeviceSize tailReserve = 0)
            : _allocator(allocator)
            , _framesInFlight(framesInFlight)
            , _alignment(offsetAlignment > 0 ? offsetAlignment : 1)
            , _tailReserve(tailReserve)
        {
            createBuffer(alignUp(regionSize, _alignment));
        }

        /**
         * Reallocates to fit the previous frame's demand; false when nothing changed. The
         * caller idles the device first and rewrites the descriptor sets naming the buffer
         * after (VulkanGraphicsDevice::growUniformRingIfNeeded). Frees the buffers spills left.
         */
        bool growIfNeeded()
        {
            releaseRetired();
            if (_requestedBytes <= _regionSize) {
                return false;
            }
            const VkDeviceSize wanted = alignUp(
                std::max(_requestedBytes, _regionSize * 2), _alignment);
            const VkDeviceSize previous = _regionSize;
            createBuffer(wanted);
            spdlog::info("VulkanUniformRingBuffer: a frame asked for {} bytes where {} fit; "
                         "grown to {} a frame ({} MB)",
                         _requestedBytes, previous, _regionSize, _totalSize / (1024 * 1024));
            _requestedBytes = 0;
            ++_growths;
            return true;
        }

        /**
         * Mid-frame: moves to a larger buffer with every byte at its offset and room for at
         * least `minBytes` more, which this frame's later allocations take. The buffer left
         * stays alive for the draws already recorded against it, until growIfNeeded. The caller
         * binds the draws that follow through descriptor sets naming buffer(). False when the
         * buffer could not be made.
         */
        [[nodiscard]] bool spill(const VkDeviceSize minBytes)
        {
            const VkDeviceSize wanted = alignUp(
                std::max({alignUp(minBytes, _alignment), _regionSize, _extensionSize * 2}), _alignment);
            const VkDeviceSize total = _totalSize + wanted + _tailReserve;
            if (total > std::numeric_limits<uint32_t>::max()) {
                return false;
            }
            Storage next;
            if (!allocateStorage(total, next)) {
                return false;
            }
            std::memcpy(next.mapped, _mapped, _totalSize);
            if (vmaFlushAllocation(_allocator, next.allocation, 0, _totalSize) != VK_SUCCESS) {
                vmaDestroyBuffer(_allocator, next.buffer, next.allocation);
                return false;
            }
            _retired.push_back({_buffer, _allocation, _mapped});
            _extensionBase = _totalSize;
            _extensionSize = wanted;
            _extensionCursor = 0;
            _buffer = next.buffer;
            _allocation = next.allocation;
            _mapped = next.mapped;
            _totalSize = total;
            if (!_overflowed) {
                _overflowed = true;
                ++_overflowFrames;
            }
            return true;
        }

    private:
        struct Storage
        {
            VkBuffer buffer = VK_NULL_HANDLE;
            VmaAllocation allocation = VK_NULL_HANDLE;
            uint8_t* mapped = nullptr;
        };

        bool allocateStorage(const VkDeviceSize size, Storage& out) const
        {
            VkBufferCreateInfo bufInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bufInfo.size = size;
            // Palettes share the ring, read as storage buffers.
            bufInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;

            VmaAllocationCreateInfo allocInfo{};
            allocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
            allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

            VmaAllocationInfo info{};
            const VkResult result =
                vmaCreateBuffer(_allocator, &bufInfo, &allocInfo, &out.buffer, &out.allocation, &info);
            if (result != VK_SUCCESS || info.pMappedData == nullptr) {
                if (out.buffer != VK_NULL_HANDLE) {
                    vmaDestroyBuffer(_allocator, out.buffer, out.allocation);
                    out = {};
                }
                return false;
            }
            out.mapped = static_cast<uint8_t*>(info.pMappedData);
            return true;
        }

        void releaseRetired()
        {
            for (const Storage& old : _retired) {
                vmaDestroyBuffer(_allocator, old.buffer, old.allocation);
            }
            _retired.clear();
        }

        void createBuffer(const VkDeviceSize regionSize)
        {
            if (_buffer != VK_NULL_HANDLE) {
                vmaDestroyBuffer(_allocator, _buffer, _allocation);
                _buffer = VK_NULL_HANDLE;
                _allocation = VK_NULL_HANDLE;
                _mapped = nullptr;
            }
            _regionSize = regionSize;
            _totalSize = _regionSize * _framesInFlight + _tailReserve;
            _extensionBase = 0;
            _extensionSize = 0;
            _extensionCursor = 0;

            Storage storage;
            if (!allocateStorage(_totalSize, storage)) {
                throw std::runtime_error(
                    "VulkanUniformRingBuffer: failed to create mapped uniform buffer");
            }
            _buffer = storage.buffer;
            _allocation = storage.allocation;
            _mapped = storage.mapped;
        }

    public:
        ~VulkanUniformRingBuffer()
        {
            if (_allocator != VK_NULL_HANDLE) {
                releaseRetired();
                if (_buffer != VK_NULL_HANDLE) {
                    vmaDestroyBuffer(_allocator, _buffer, _allocation);
                }
            }
        }

        VulkanUniformRingBuffer(const VulkanUniformRingBuffer&) = delete;
        VulkanUniformRingBuffer& operator=(const VulkanUniformRingBuffer&) = delete;

        // The caller has waited on this frame index's fence, and has called growIfNeeded: an
        // extension belongs to the frame that spilled.
        void beginFrame(uint32_t frameIndex)
        {
            _frameIndex = frameIndex % _framesInFlight;
            _cursor = 0;
            _extensionCursor = 0;
            _requestedBytes = 0;
            _overflowed = false;
        }

        // The absolute offset of the copy, for a dynamic offset. Empty when neither the frame's
        // region nor its extension has room: the caller spills and asks again, or skips the
        // draw rather than alias another allocation.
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
            VkDeviceSize offset = 0;
            if (aligned <= _regionSize && _cursor <= _regionSize - aligned) {
                offset = _frameIndex * _regionSize + _cursor;
                if (offset > std::numeric_limits<uint32_t>::max()) {
                    return std::nullopt;
                }
                _cursor += aligned;
            } else if (aligned <= _extensionSize && _extensionCursor <= _extensionSize - aligned) {
                offset = _extensionBase + _extensionCursor;
                _extensionCursor += aligned;
            } else {
                return std::nullopt;
            }
            std::memcpy(_mapped + offset, data, size);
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
        [[nodiscard]] VkDeviceSize usedBytes() const { return _cursor + _extensionCursor; }
        [[nodiscard]] VkDeviceSize capacityPerFrame() const { return _regionSize; }

        [[nodiscard]] UniformRingStats stats() const
        {
            return {_regionSize, _requestedBytes, _peakRequestedBytes, _growths, _overflowFrames};
        }

    private:
        VkDeviceSize _requestedBytes = 0;
        VkDeviceSize _peakRequestedBytes = 0;
        uint32_t _growths = 0;
        uint32_t _overflowFrames = 0;   // frames that spilled
        bool _overflowed = false;       // this frame

        VmaAllocator _allocator = VK_NULL_HANDLE;
        VkBuffer _buffer = VK_NULL_HANDLE;
        VmaAllocation _allocation = VK_NULL_HANDLE;
        uint8_t* _mapped = nullptr;

        uint32_t _framesInFlight = 1;
        VkDeviceSize _alignment = 1;
        VkDeviceSize _tailReserve = 0;
        VkDeviceSize _regionSize = 0;
        VkDeviceSize _totalSize = 0;

        // The spilling frame's extra room, after everything the buffer held before the spill.
        VkDeviceSize _extensionBase = 0;
        VkDeviceSize _extensionSize = 0;
        VkDeviceSize _extensionCursor = 0;
        std::vector<Storage> _retired;

        uint32_t _frameIndex = 0;
        VkDeviceSize _cursor = 0;
    };
}

#endif // VISUTWIN_HAS_VULKAN

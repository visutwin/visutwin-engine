// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 15.09.2026
//
// Sizing and upload of the WideLineRenderer's segment buffer, apart from it so a stub device can
// test it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"

namespace visutwin::canvas::wideline
{
    /// Capacity for `required` records: never shrinks, grows geometrically.
    [[nodiscard]] inline int segmentBufferCapacity(const int currentCapacity, const int required)
    {
        if (required <= currentCapacity) {
            return currentCapacity;
        }
        return std::max(required, currentCapacity * 2);
    }

    /**
     * Uploads `count` records into the FRONT of `buffer`, reallocating only when too small, and
     * updates `capacity`. The payload is always the buffer's full size (setData takes nothing else);
     * the tail is zeroed and not drawn, the instance count being explicit (setStorageDraw). A count
     * of zero uploads nothing. False when the device refused.
     */
    inline bool uploadSegmentRecords(GraphicsDevice& device, std::shared_ptr<VertexBuffer>& buffer,
        int& capacity, const uint8_t* records, const int count, const int recordSize)
    {
        if (count <= 0) {
            return true;
        }

        const int currentCapacity = buffer != nullptr ? capacity : 0;
        const int newCapacity = segmentBufferCapacity(currentCapacity, count);

        std::vector<uint8_t> bytes(static_cast<size_t>(newCapacity) * static_cast<size_t>(recordSize), 0);
        std::memcpy(bytes.data(), records, static_cast<size_t>(count) * static_cast<size_t>(recordSize));

        if (buffer == nullptr || newCapacity != currentCapacity) {
            auto format = std::make_shared<VertexFormat>(recordSize, true, false);
            VertexBufferOptions options;
            options.usage = BUFFER_DYNAMIC;
            options.data = std::move(bytes);
            buffer = device.createVertexBuffer(format, newCapacity, options);
            capacity = buffer != nullptr ? newCapacity : 0;
            return buffer != nullptr;
        }

        return buffer->setData(bytes);
    }

    /**
     * One segment buffer per frame in flight (frames-in-flight rule). `upload` writes the slot of the
     * frame named by `frameKey` (renderVersion()): a new key moves to the next slot, the same key
     * rewrites it. Each slot grows on its own.
     */
    struct SegmentBufferRing
    {
        struct Slot
        {
            std::shared_ptr<VertexBuffer> buffer;
            int capacity = 0;
        };

        std::vector<Slot> slots;
        size_t current = 0;
        bool written = false;
        int lastKey = 0;

        /// Null when the device refused, or for a count of zero.
        std::shared_ptr<VertexBuffer> upload(GraphicsDevice& device, const uint8_t* records, const int count,
            const int recordSize, const int frameKey)
        {
            if (count <= 0) {
                return nullptr;
            }
            const size_t size = static_cast<size_t>(std::max(device.maxFramesInFlight(), 1));
            if (slots.size() != size) {
                slots.resize(size);
                current = 0;
                written = false;
            }
            if (written && frameKey != lastKey) {
                current = (current + 1) % slots.size();
            }
            written = true;
            lastKey = frameKey;

            Slot& slot = slots[current];
            if (!uploadSegmentRecords(device, slot.buffer, slot.capacity, records, count, recordSize)) {
                return nullptr;
            }
            return slot.buffer;
        }
    };
}

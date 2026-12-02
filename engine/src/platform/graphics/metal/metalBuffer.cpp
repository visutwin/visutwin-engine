// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.07.2025
//
#include "metalBuffer.h"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace visutwin::canvas::gpu
{
    MetalBuffer::~MetalBuffer()
    {
        if (_buffer)
        {
            _buffer->release();
        }
    }

    void MetalBuffer::allocate(MTL::Device* device, size_t size)
    {
        assert(!_buffer && "Buffer already allocated");

        auto options = MTL::StorageModeShared;
        _buffer = device->newBuffer(size, options);

        auto label = "";
        if (_usageFlags & VERTEX) {
            label = "VertexBuffer";
        } else if (_usageFlags & INDEX) {
            label = "IndexBuffer";
        } else if (_usageFlags & UNIFORM) {
            label = "UniformBuffer";
        } else if (_usageFlags & STORAGE) {
            label = "StorageBuffer";
        }
        _buffer->addDebugMarker(NS::String::string(label, NS::UTF8StringEncoding), NS::Range(0, size - 1));
    }

    void MetalBuffer::write(size_t bufferOffset, const void* data, size_t dataSize) const
    {
        assert(bufferOffset + dataSize <= size());

        memcpy(static_cast<uint8_t*>(_buffer->contents()) + bufferOffset, data, dataSize);
    }

    void MetalBuffer::unlock(MetalGraphicsDevice* device, const std::vector<uint8_t>& storage)
    {
        assert(device != nullptr && "Cannot unlock buffer without valid device");

        if (!_buffer) {
            // Padded to a multiple of 4 bytes.
            size_t size = (storage.size() + 3) & ~3;

            _usageFlags = static_cast<BufferUsage>(_usageFlags | BufferUsage::COPY_DST);

            allocate(device, size);
        }

        if (storage.empty()) {
            return;
        }

        // The buffer may be padded past, or larger than a shrunk, storage: copy only what it holds.
        const size_t totalSize = std::min(storage.size(), static_cast<size_t>(_buffer->length()));

        write(0, storage.data(), totalSize);

        // trace: fires on every write.
        spdlog::trace("WriteBuffer: {} (size: {} bytes)", _buffer->label()->utf8String(), totalSize);
    }

    void MetalBuffer::allocate(MetalGraphicsDevice* device, size_t size)
    {
        assert(!_buffer && "Buffer already allocated");

        if (!device) {
            spdlog::error("Cannot allocate buffer without valid device");
            return;
        }

        MTL::ResourceOptions options = MTL::ResourceStorageModeShared;
        if (_usageFlags & UNIFORM) {
            options |= MTL::ResourceCPUCacheModeDefaultCache;
        } else {
            options |= MTL::ResourceCPUCacheModeWriteCombined;
        }

        _buffer = device->raw()->newBuffer(size, options);

        const char* label = "";
        if (_usageFlags & VERTEX) {
            label = "VertexBuffer";
        } else if (_usageFlags & INDEX) {
            label = "IndexBuffer";
        } else if (_usageFlags & UNIFORM) {
            label = "UniformBuffer";
        } else if (_usageFlags & STORAGE) {
            label = "StorageBuffer";
        }
        _buffer->setLabel(NS::String::string(label, NS::UTF8StringEncoding));

        // trace: fires per allocation, per frame for dynamically sized buffers.
        spdlog::trace("Allocated Metal buffer: {} (size: {} bytes)", label, size);
    }

    void MetalBuffer::upload(GraphicsDevice* device, const void* data, size_t dataSize)
    {
        auto* metalDevice = static_cast<MetalGraphicsDevice*>(device);
        if (!_buffer) {
            allocate(metalDevice, dataSize);
        }
        if (data && dataSize > 0) {
            write(0, data, dataSize);
        }
    }

    void MetalBuffer::adoptBuffer(MTL::Buffer* buffer)
    {
        if (_buffer) {
            _buffer->release();
        }
        _buffer = buffer;
        if (_buffer) {
            _buffer->retain();
        }
    }
}

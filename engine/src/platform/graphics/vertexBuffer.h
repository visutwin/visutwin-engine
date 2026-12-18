// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.09.2025
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "constants.h"
#include "vertexFormat.h"

namespace visutwin::canvas
{
    class GraphicsDevice;

    struct VertexBufferOptions
    {
        BufferUsage usage = BUFFER_STATIC;

        std::vector<uint8_t> data;
    };

    struct DeviceVRAM;

    /**
     * Vertex data (or any GPU storage) the application hands the graphics hardware.
     */
    class VertexBuffer
    {
    public:
        VertexBuffer(GraphicsDevice* graphicsDevice, std::shared_ptr<VertexFormat> format, int numVertices,
            const VertexBufferOptions& options = VertexBufferOptions{});

        virtual ~VertexBuffer();

        std::shared_ptr<VertexFormat> format() const { return _format; }

        bool setData(const std::vector<uint8_t>& data);

        /// The same from `size` bytes at `data`, for a caller whose data is not a byte vector.
        bool setData(const void* data, size_t size);

        /**
         * Overwrites `size` bytes at `offset`, CPU copy and GPU, leaving the rest. On Metal a
         * range a frame in flight still draws must not be rewritten (maxFramesInFlight). False,
         * writing nothing, when the range does not fit.
         */
        bool writeRange(size_t offset, const void* data, size_t size);

        // Sends the CPU copy to the GPU.
        virtual void unlock() = 0;

        int numVertices() const { return _numVertices; }
        /// GPU size in bytes (also for a zero-copy buffer, whose storage() is empty).
        int numBytes() const { return _numBytes; }
        BufferUsage usage() const { return _usage; }
        /// Null once detached from a device it outlived.
        GraphicsDevice* device() const { return _device; }

        virtual void* nativeBuffer() const { return nullptr; }

        /// Copies a range of the GPU buffer into `out`, BLOCKING: for what a kernel wrote, which
        /// storage() never holds. False out of bounds or when the backend cannot (Vulkan refuses
        /// while a frame or offline scope records).
        virtual bool read(size_t /*offset*/, size_t /*size*/, void* /*out*/) { return false; }

        /// Counts the buffer as STORAGE in the VRAM statistics; call wherever it is bound as such.
        void markStorageUse();
        [[nodiscard]] bool storageUse() const { return _storageUse; }

        /** The CPU copy the buffer was made or last written from. */
        const std::vector<uint8_t>& storage() const { return _storage; }

    protected:
        /// Zero-copy: no CPU storage; the subclass supplies the GPU buffer.
        VertexBuffer(GraphicsDevice* device, std::shared_ptr<VertexFormat> format,
            int numVertices, int numBytes);

        /// Sends a range of `_storage` to the GPU; the default sends the whole buffer.
        virtual void uploadRange(size_t /*offset*/, size_t /*size*/) { unlock(); }

        /// Releases the GPU buffer while the device can still free it; uploads and reads must
        /// then do nothing.
        virtual void releaseGpuBuffer() {}

        /// Null once the device has been torn down.
        GraphicsDevice* _device;

        std::vector<uint8_t> _storage;

    private:
        friend class GraphicsDevice;

        /// Called by the device during teardown: releases the GPU buffer and VRAM share and
        /// forgets the device. The CPU copy stays.
        void detachFromDevice();

        /// Both constructors call it.
        void attachToDevice();

        void adjustVramSizeTracking(DeviceVRAM& vram, int size);

        bool _storageUse = false;

        static int _nextId;

        std::shared_ptr<VertexFormat> _format;
        int _numVertices;
        int _numBytes;
        BufferUsage _usage;
        int _id;
    };
}

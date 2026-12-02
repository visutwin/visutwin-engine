// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.09.2025
//
#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>

namespace visutwin::canvas
{
    enum IndexFormat {
        INDEXFORMAT_UINT8 = 0,
        INDEXFORMAT_UINT16 = 1,
        INDEXFORMAT_UINT32 = 2
    };

    class GraphicsDevice;
    struct DeviceVRAM;

    /// Bytes per index: VRAM tracking and every backend upload derive from it.
    constexpr int indexFormatBytes(const IndexFormat format)
    {
        switch (format) {
        case INDEXFORMAT_UINT8:  return 1;
        case INDEXFORMAT_UINT16: return 2;
        case INDEXFORMAT_UINT32: return 4;
        }
        return 0;
    }

    /**
     * Index values into a VertexBuffer, usually set on a Mesh.
     */
    class IndexBuffer
    {
    public:
        IndexBuffer(GraphicsDevice* graphicsDevice, IndexFormat format, int numIndices);

        // Releases the buffer's VRAM share.
        virtual ~IndexBuffer();

        IndexFormat format() const { return _format; }

        int numIndices() const { return _numIndices; }

        /// What VRAM tracking counts.
        int numBytes() const { return _numBytes; }

        virtual void* nativeBuffer() const { return nullptr; }

        virtual bool setData(const std::vector<uint8_t>& data) { (void)data; return false; }

        /// Overwrites a byte range in the buffer's own index format, leaving the rest (the
        /// hazard of VertexBuffer::writeRange). The buffer must hold data already (setData).
        /// False when the backend cannot or the range does not fit.
        virtual bool writeRange(size_t /*offset*/, const void* /*data*/, size_t /*size*/) { return false; }

        /** The CPU copy (BatchManager reads indices from it). */
        const std::vector<uint8_t>& storage() const { return _storage; }

    protected:
        /// Releases the GPU buffer while the device can still free it; setData and writeRange
        /// must then do nothing.
        virtual void releaseGpuBuffer() {}

    private:
        friend class GraphicsDevice;

        /// Called by the device during teardown: releases the GPU buffer and VRAM share and
        /// forgets the device. The CPU copy stays.
        void detachFromDevice();

        static int _nextId;

        static void adjustVramSizeTracking(DeviceVRAM& vram, int size);

    protected:
        /// Null once the device has been torn down.
        GraphicsDevice* _device = nullptr;
        std::vector<uint8_t> _storage;

    private:
        IndexFormat _format;

        int _numIndices;

        int _numBytes = 0;
    };
}

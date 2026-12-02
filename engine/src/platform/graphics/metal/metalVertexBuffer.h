// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 25.10.2025
//
#pragma once

#include "metalBuffer.h"
#include "platform/graphics/vertexBuffer.h"

namespace visutwin::canvas
{
    class MetalVertexBuffer : public VertexBuffer, gpu::MetalBuffer
    {
    public:
        MetalVertexBuffer(GraphicsDevice* graphicsDevice, const std::shared_ptr<VertexFormat>& format, int numVertices,
            const VertexBufferOptions& options = VertexBufferOptions{});

        /// Adopts an externally created MTL::Buffer the GPU fills (marching cubes): no CPU copy.
        MetalVertexBuffer(GraphicsDevice* device, const std::shared_ptr<VertexFormat>& format,
            int numVertices, MTL::Buffer* externalBuffer);

        void unlock() override;

        [[nodiscard]] MTL::Buffer* raw() const { return gpu::MetalBuffer::raw(); }

        void* nativeBuffer() const override { return raw(); }

        bool read(size_t offset, size_t size, void* out) override;

    protected:
        void uploadRange(size_t offset, size_t size) override;
        void releaseGpuBuffer() override { releaseBuffer(); }
    };
}

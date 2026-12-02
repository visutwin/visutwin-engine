// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// GPU marching cubes isosurface extraction (Metal only, embedded MSL): a pass that counts
// each cell's vertices, then one that writes them in the engine's 56-byte vertex layout.
//
#pragma once

#include <cstdint>
#include <vector>
#include <Metal/Metal.hpp>

namespace visutwin::canvas
{
    class MetalGraphicsDevice;
    class Texture;

    /// Must match MCParams in the embedded MSL.
    struct alignas(16) MCComputeParams
    {
        uint32_t dimsX, dimsY, dimsZ;   ///< Volume dimensions in voxels.
        float    isovalue;                ///< Isosurface threshold.
        float    domainMinX, domainMinY, domainMinZ;
        float    _pad0;
        float    domainMaxX, domainMaxY, domainMaxZ;
        float    _pad1;
        float    texelSizeX, texelSizeY, texelSizeZ; ///< 1.0 / (dims - 1)
        uint32_t maxVertices;             ///< Safety cap for output buffer.
        uint32_t flipNormals;             ///< 0 = outward (low-to-high), 1 = inward.
        float    _pad2[3];
    };
    static_assert(sizeof(MCComputeParams) == 80,
        "MCComputeParams must be 80 bytes to match MSL layout");

    /// The caller owns vertexBuffer: release it or adopt it into a VertexBuffer.
    struct MCExtractResult
    {
        MTL::Buffer* vertexBuffer = nullptr;  ///< 56-byte VertexData per vertex. Caller owns.
        uint32_t     vertexCount  = 0;        ///< Number of vertices (triangles*3).
        bool         success      = false;
    };

    /// Result of a multi-isovalue batch extraction.
    struct MCBatchResult
    {
        struct Layer {
            MTL::Buffer* vertexBuffer = nullptr;  ///< Caller takes ownership.
            uint32_t     vertexCount  = 0;
        };
        std::vector<Layer> layers;
        bool success = false;
    };

    /// GPU marching cubes. Each extraction's output buffers go to the caller. Main thread only.
    class MetalMarchingCubesPass
    {
    public:
        explicit MetalMarchingCubesPass(MetalGraphicsDevice* device);
        ~MetalMarchingCubesPass();

        MetalMarchingCubesPass(const MetalMarchingCubesPass&) = delete;
        MetalMarchingCubesPass& operator=(const MetalMarchingCubesPass&) = delete;

        /// One isosurface of an R32Float volume texture.
        MCExtractResult extract(Texture* volumeTexture, const MCComputeParams& params);

        /// One isosurface per isovalue, each in its own buffer; `flipNormals` per layer.
        MCBatchResult extractBatch(Texture* volumeTexture,
                                   const MCComputeParams& baseParams,
                                   const std::vector<float>& isovalues,
                                   const std::vector<bool>& flipNormals = {});

        [[nodiscard]] bool isReady() const { return resourcesReady_; }

        /// Waits for the last extraction's vertices. Only CPU reads need it; extractions return
        /// once queued, and drawing is ordered on the same queue.
        void waitUntilCompleted();

    private:
        void ensureResources();

        /// Null on failure; the caller owns it.
        MTL::Buffer* allocateVertexBuffer(uint32_t vertexCount);

        MetalGraphicsDevice* device_;

        MTL::ComputePipelineState* classifyPipeline_ = nullptr;
        MTL::ComputePipelineState* generatePipeline_ = nullptr;

        MTL::Buffer* edgeTableBuffer_ = nullptr;   // 256 x uint16_t = 512 bytes
        MTL::Buffer* triTableBuffer_  = nullptr;    // 256 x 16 x int8_t = 4096 bytes

        MTL::Buffer* counterBuffer_   = nullptr;    // single atomic_uint (StorageModeShared)
        MTL::Buffer* uniformBuffer_   = nullptr;    // MCComputeParams (80 bytes)

        MTL::SamplerState* fieldSampler_ = nullptr;

        bool resourcesReady_ = false;

        // The last extraction's vertex-generation work, retained for waitUntilCompleted().
        MTL::CommandBuffer* lastCommandBuffer_ = nullptr;
        void keepLast(MTL::CommandBuffer* commandBuffer);
    };

} // namespace visutwin::canvas

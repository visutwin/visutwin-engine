// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Triple-buffered, lock-free single-producer single-consumer texture streaming (video, live
// simulation feeds).
//
// Usage:
//   MetalTextureStream stream(device, {1920, 1080});
//
//   // Producer (any thread):
//   auto* tex = stream.beginWrite();
//   stream.writeRegion(pixels, bytesPerRow, region);
//   stream.endWrite();
//
//   // Consumer (render thread):
//   auto* readTex = stream.acquireForRead();
//   metalTexture->setExternalTexture(readTex);
//   // ... render ...
//   stream.endFrame(commandBuffer);
//
#pragma once

#include <Metal/Metal.hpp>
#include <dispatch/dispatch.h>
#include <array>
#include <atomic>
#include <cstdint>

namespace visutwin::canvas
{
    /**
     * Three textures rotate through Write (the CPU fills it), Ready (latest complete frame) and
     * Read (the GPU's), so the CPU never writes a texture the GPU reads. Single producer, single
     * consumer: several producers need a mutex around beginWrite/endWrite.
     */
    class MetalTextureStream
    {
    public:
        static constexpr int kNumSlots = 3;

        struct Descriptor
        {
            uint32_t width  = 1920;
            uint32_t height = 1080;
            MTL::PixelFormat format = MTL::PixelFormatBGRA8Unorm;
            bool writeCombined = true;   ///< CPU write-only (bypasses the cache)
            const char* label = "TextureStream";
        };

        MetalTextureStream(MTL::Device* device, const Descriptor& desc);
        ~MetalTextureStream();

        MetalTextureStream(const MetalTextureStream&) = delete;
        MetalTextureStream& operator=(const MetalTextureStream&) = delete;
        MetalTextureStream(MetalTextureStream&&) = delete;
        MetalTextureStream& operator=(MetalTextureStream&&) = delete;

        // ── Producer API (producer thread) ─────────────────────────────

        /// The texture to write into; blocks while every slot is in flight.
        MTL::Texture* beginWrite();

        /// replaceRegion on the write texture, between beginWrite() and endWrite().
        void writeRegion(const void* data, size_t bytesPerRow,
                         MTL::Region region, uint32_t mipLevel = 0);

        /// The written texture becomes the ready frame.
        void endWrite();

        /// Publishes a texture the stream does not own (CVMetalTextureCache): the caller keeps it
        /// alive until the next publishExternal() or endWrite().
        void publishExternal(MTL::Texture* externalTexture);

        // ── Consumer API (render thread) ───────────────────────────────

        /// The latest complete frame, or nullptr before the first is published.
        MTL::Texture* acquireForRead();

        /// Recycles the read slot when `commandBuffer` completes: pass the frame's LAST one.
        void endFrame(MTL::CommandBuffer* commandBuffer);

        [[nodiscard]] uint32_t width() const { return _desc.width; }
        [[nodiscard]] uint32_t height() const { return _desc.height; }
        [[nodiscard]] MTL::PixelFormat format() const { return _desc.format; }

        [[nodiscard]] uint64_t framesPublished() const { return _publishCount.load(std::memory_order_relaxed); }

        /// Frames overwritten in Ready before the GPU took them.
        [[nodiscard]] uint64_t framesDropped() const { return _dropCount.load(std::memory_order_relaxed); }

        [[nodiscard]] bool hasNewFrame() const { return _hasPublished; }

    private:
        Descriptor _desc;

        std::array<MTL::Texture*, kNumSlots> _textures{};
        dispatch_semaphore_t _slotSemaphore = nullptr;  ///< count = kNumSlots

        // Always three distinct slots.
        std::atomic<int> _writeIndex{0};
        std::atomic<int> _readyIndex{1};
        std::atomic<int> _readIndex{2};

        // When set, acquireForRead() returns it instead of rotating.
        std::atomic<MTL::Texture*> _externalReady{nullptr};

        std::atomic<uint64_t> _publishCount{0};
        std::atomic<uint64_t> _dropCount{0};

        bool _hasPublished = false;  ///< consumer side
    };

}  // namespace visutwin::canvas

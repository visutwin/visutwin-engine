// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Triple-buffered texture streaming.
//
#include "metalTextureStream.h"

#include <cassert>
#include <string>
#include <spdlog/spdlog.h>

namespace visutwin::canvas
{
    MetalTextureStream::MetalTextureStream([[maybe_unused]] MTL::Device* device, const Descriptor& desc)
        : _desc(desc)
    {
        assert(device && "MetalTextureStream requires a valid MTL::Device");
        assert(desc.width > 0 && desc.height > 0 && "Texture dimensions must be positive");

        auto* texDesc = MTL::TextureDescriptor::texture2DDescriptor(
            desc.format, desc.width, desc.height, /*mipmapped=*/false);

        texDesc->setStorageMode(MTL::StorageModeShared);
        texDesc->setUsage(MTL::TextureUsageShaderRead);

        if (desc.writeCombined) {
            texDesc->setCpuCacheMode(MTL::CPUCacheModeWriteCombined);
        }

        for (int i = 0; i < kNumSlots; ++i) {
            _textures[i] = device->newTexture(texDesc);
            if (_textures[i]) {
                auto labelStr = std::string(desc.label) + "_" + std::to_string(i);
                _textures[i]->setLabel(
                    NS::String::string(labelStr.c_str(), NS::UTF8StringEncoding));
            }
        }

        texDesc->release();

        _slotSemaphore = dispatch_semaphore_create(kNumSlots);

        spdlog::info("[MetalTextureStream] Created: {}x{} {} ({} slots, {:.1f} MB total)",
            desc.width, desc.height,
            desc.format == MTL::PixelFormatBGRA8Unorm ? "BGRA8" :
            desc.format == MTL::PixelFormatRGBA8Unorm ? "RGBA8" :
            desc.format == MTL::PixelFormatRGBA16Float ? "RGBA16F" :
            desc.format == MTL::PixelFormatR32Float ? "R32F" : "other",
            kNumSlots,
            static_cast<double>(kNumSlots * desc.width * desc.height * 4) / (1024.0 * 1024.0));
    }

    MetalTextureStream::~MetalTextureStream()
    {
        for (auto& tex : _textures) {
            if (tex) {
                tex->release();
                tex = nullptr;
            }
        }

        spdlog::info("[MetalTextureStream] Destroyed: {} frames published, {} dropped",
            _publishCount.load(std::memory_order_relaxed),
            _dropCount.load(std::memory_order_relaxed));
    }

    // ── Producer API ───────────────────────────────────────────────────

    MTL::Texture* MetalTextureStream::beginWrite()
    {
        dispatch_semaphore_wait(_slotSemaphore, DISPATCH_TIME_FOREVER);

        const int idx = _writeIndex.load(std::memory_order_acquire);
        return _textures[idx];
    }

    void MetalTextureStream::writeRegion(const void* data, size_t bytesPerRow,
                                          MTL::Region region, uint32_t mipLevel)
    {
        assert(data && "writeRegion: data must not be null");

        const int idx = _writeIndex.load(std::memory_order_acquire);
        _textures[idx]->replaceRegion(region, mipLevel, 0, data, bytesPerRow, 0);
    }

    void MetalTextureStream::endWrite()
    {
        // Latest frame wins: a ready frame the consumer has not taken counts as dropped.
        const int oldWrite = _writeIndex.load(std::memory_order_acquire);
        const int oldReady = _readyIndex.load(std::memory_order_acquire);

        _readyIndex.store(oldWrite, std::memory_order_release);
        _writeIndex.store(oldReady, std::memory_order_release);

        _publishCount.fetch_add(1, std::memory_order_relaxed);
        _hasPublished = true;
    }

    void MetalTextureStream::publishExternal(MTL::Texture* externalTexture)
    {
        assert(externalTexture && "publishExternal: texture must not be null");
        _externalReady.store(externalTexture, std::memory_order_release);
        _publishCount.fetch_add(1, std::memory_order_relaxed);
        _hasPublished = true;
    }

    // ── Consumer API ───────────────────────────────────────────────────

    MTL::Texture* MetalTextureStream::acquireForRead()
    {
        auto* ext = _externalReady.exchange(nullptr, std::memory_order_acq_rel);
        if (ext) {
            return ext;
        }

        if (!_hasPublished) {
            return nullptr;
        }

        const int oldReady = _readyIndex.load(std::memory_order_acquire);
        const int oldRead  = _readIndex.load(std::memory_order_acquire);

        _readIndex.store(oldReady, std::memory_order_release);
        _readyIndex.store(oldRead, std::memory_order_release);

        return _textures[_readIndex.load(std::memory_order_acquire)];
    }

    void MetalTextureStream::endFrame(MTL::CommandBuffer* commandBuffer)
    {
        assert(commandBuffer && "endFrame: commandBuffer must not be null");

        dispatch_semaphore_t sem = _slotSemaphore;
        commandBuffer->addCompletedHandler(^(MTL::CommandBuffer*) {
            dispatch_semaphore_signal(sem);
        });
    }

}  // namespace visutwin::canvas

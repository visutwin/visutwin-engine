// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.08.2025
//

#include "metalTexture.h"

#include <algorithm>
#include <cstring>
#include <vector>
#include <spdlog/spdlog.h>
#include "metalGraphicsDevice.h"

namespace visutwin::canvas::gpu
{
    bool readMetalTexture(MTL::Device* device, MTL::CommandQueue* queue,
        MTL::Texture* source, const TextureReadRegion& region,
        const uint32_t bytesPerPixel, uint8_t* out, const size_t outSize)
    {
        if (!device || !queue || !source || !out || bytesPerPixel == 0) {
            return false;
        }
        const size_t rowPitch = static_cast<size_t>(region.width) * bytesPerPixel;
        const size_t slicePitch = rowPitch * region.height;
        const size_t size = slicePitch * region.depth;
        if (outSize < size) {
            spdlog::error("readMetalTexture: destination holds {} bytes, the region needs {}", outSize, size);
            return false;
        }

        // Staging is the size of the region, not of the source.
        MTL::Buffer* staging = device->newBuffer(size, MTL::ResourceStorageModeShared);
        if (!staging) {
            spdlog::error("readMetalTexture: failed to allocate a {}-byte staging buffer", size);
            return false;
        }

        MTL::CommandBuffer* buffer = queue->commandBuffer();
        MTL::BlitCommandEncoder* blit = buffer ? buffer->blitCommandEncoder() : nullptr;
        if (!blit) {
            staging->release();
            spdlog::error("readMetalTexture: failed to open a blit encoder");
            return false;
        }
        encodeTextureToBuffer(blit, source, region, rowPitch, staging);
        blit->endEncoding();
        buffer->commit();
        buffer->waitUntilCompleted();

        std::memcpy(out, staging->contents(), size);
        staging->release();
        return true;
    }

    void encodeTextureToBuffer(MTL::BlitCommandEncoder* blit, MTL::Texture* source,
        const TextureReadRegion& region, const size_t rowPitch, MTL::Buffer* destination)
    {
        // A volume's slices are its z range, at slice 0; a cubemap face or an array layer is
        // a slice of its own.
        const bool volume = source->textureType() == MTL::TextureType3D;
        blit->copyFromTexture(source, volume ? 0 : region.face, region.mipLevel,
            MTL::Origin(region.x, region.y, volume ? region.face : 0),
            MTL::Size(region.width, region.height, volume ? region.depth : 1),
            destination, 0, rowPitch, rowPitch * region.height);
    }

    namespace
    {
        MTL::PixelFormat pixelFormatToMetal(const PixelFormat format)
        {
            switch (format) {
            case PixelFormat::PIXELFORMAT_RGB8:
                return MTL::PixelFormatRGBA8Unorm;
            case PixelFormat::PIXELFORMAT_RGBA8:
                return MTL::PixelFormatRGBA8Unorm;
            case PixelFormat::PIXELFORMAT_BGRA8:
                return MTL::PixelFormatBGRA8Unorm;
            case PixelFormat::PIXELFORMAT_RGBA16F:
                return MTL::PixelFormatRGBA16Float;
            case PixelFormat::PIXELFORMAT_RGBA32F:
                return MTL::PixelFormatRGBA32Float;
            case PixelFormat::PIXELFORMAT_RG11B10F:
                return MTL::PixelFormatRG11B10Float;
            case PixelFormat::PIXELFORMAT_R32F:
                return MTL::PixelFormatR32Float;
            case PixelFormat::PIXELFORMAT_RG32F:
                return MTL::PixelFormatRG32Float;
            case PixelFormat::PIXELFORMAT_R16F:
                return MTL::PixelFormatR16Float;
            case PixelFormat::PIXELFORMAT_R16:
                return MTL::PixelFormatR16Unorm;
            case PixelFormat::PIXELFORMAT_R8:
                return MTL::PixelFormatR8Unorm;
            case PixelFormat::PIXELFORMAT_RG8:
                return MTL::PixelFormatRG8Unorm;
            case PixelFormat::PIXELFORMAT_R8I:
                return MTL::PixelFormatR8Sint;
            case PixelFormat::PIXELFORMAT_R8U:
                return MTL::PixelFormatR8Uint;
            case PixelFormat::PIXELFORMAT_R16I:
                return MTL::PixelFormatR16Sint;
            case PixelFormat::PIXELFORMAT_R16U:
                return MTL::PixelFormatR16Uint;
            case PixelFormat::PIXELFORMAT_R32I:
                return MTL::PixelFormatR32Sint;
            case PixelFormat::PIXELFORMAT_R32U:
                return MTL::PixelFormatR32Uint;
            case PixelFormat::PIXELFORMAT_RG8I:
                return MTL::PixelFormatRG8Sint;
            case PixelFormat::PIXELFORMAT_RG8U:
                return MTL::PixelFormatRG8Uint;
            case PixelFormat::PIXELFORMAT_RG16I:
                return MTL::PixelFormatRG16Sint;
            case PixelFormat::PIXELFORMAT_RG16U:
                return MTL::PixelFormatRG16Uint;
            case PixelFormat::PIXELFORMAT_RG32I:
                return MTL::PixelFormatRG32Sint;
            case PixelFormat::PIXELFORMAT_RG32U:
                return MTL::PixelFormatRG32Uint;
            case PixelFormat::PIXELFORMAT_RGBA8I:
                return MTL::PixelFormatRGBA8Sint;
            case PixelFormat::PIXELFORMAT_RGBA8U:
                return MTL::PixelFormatRGBA8Uint;
            case PixelFormat::PIXELFORMAT_RGBA16I:
                return MTL::PixelFormatRGBA16Sint;
            case PixelFormat::PIXELFORMAT_RGBA16U:
                return MTL::PixelFormatRGBA16Uint;
            case PixelFormat::PIXELFORMAT_RGBA32I:
                return MTL::PixelFormatRGBA32Sint;
            case PixelFormat::PIXELFORMAT_RGBA32U:
                return MTL::PixelFormatRGBA32Uint;
            case PixelFormat::PIXELFORMAT_DEPTH16:
                return MTL::PixelFormatDepth16Unorm;
            case PixelFormat::PIXELFORMAT_DEPTH:
                return MTL::PixelFormatDepth32Float;
            case PixelFormat::PIXELFORMAT_DEPTHSTENCIL:
                return MTL::PixelFormatDepth32Float_Stencil8;
            // Block-compressed, non-sRGB: shaders decode colour themselves.
            case PixelFormat::PIXELFORMAT_ASTC_4x4:
                return MTL::PixelFormatASTC_4x4_LDR;
            case PixelFormat::PIXELFORMAT_ASTC_5x5:
                return MTL::PixelFormatASTC_5x5_LDR;
            case PixelFormat::PIXELFORMAT_ASTC_6x6:
                return MTL::PixelFormatASTC_6x6_LDR;
            case PixelFormat::PIXELFORMAT_ASTC_8x8:
                return MTL::PixelFormatASTC_8x8_LDR;
            case PixelFormat::PIXELFORMAT_ASTC_10x10:
                return MTL::PixelFormatASTC_10x10_LDR;
            case PixelFormat::PIXELFORMAT_ASTC_12x12:
                return MTL::PixelFormatASTC_12x12_LDR;
            case PixelFormat::PIXELFORMAT_BC4:
                return MTL::PixelFormatBC4_RUnorm;
            case PixelFormat::PIXELFORMAT_BC5:
                return MTL::PixelFormatBC5_RGUnorm;
            case PixelFormat::PIXELFORMAT_BC6H:
                return MTL::PixelFormatBC6H_RGBUfloat;
            case PixelFormat::PIXELFORMAT_BC7:
                return MTL::PixelFormatBC7_RGBAUnorm;
            case PixelFormat::PIXELFORMAT_DXT1:
                return MTL::PixelFormatBC1_RGBA;
            case PixelFormat::PIXELFORMAT_DXT3:
                return MTL::PixelFormatBC2_RGBA;
            case PixelFormat::PIXELFORMAT_DXT5:
                return MTL::PixelFormatBC3_RGBA;
            default:
                return MTL::PixelFormatRGBA8Unorm;
            }
        }

        uint32_t bytesPerPixel(const PixelFormat format)
        {
            switch (format) {
            case PixelFormat::PIXELFORMAT_R8:
                return 1;
            case PixelFormat::PIXELFORMAT_RG8:
                return 2;
            case PixelFormat::PIXELFORMAT_RGB8:
                return 3;
            case PixelFormat::PIXELFORMAT_RGBA8:
            case PixelFormat::PIXELFORMAT_BGRA8:
                return 4;
            case PixelFormat::PIXELFORMAT_R32F:
            case PixelFormat::PIXELFORMAT_RG11B10F:
                return 4;
            case PixelFormat::PIXELFORMAT_RGBA16F:
            case PixelFormat::PIXELFORMAT_RG32F:
                return 8;
            case PixelFormat::PIXELFORMAT_RGBA32F:
                return 16;
            default: {
                // The integer formats, from the format table.
                const uint32_t size = pixelFormatBytesPerPixel(format);
                return size > 0 ? size : 4;
            }
            }
        }
    }

    MetalTexture::MetalTexture(Texture* texture) : _texture(texture)
    {
    }

    MetalTexture::~MetalTexture()
    {
        releaseLevelViews();
        if (_descriptor) {
            _descriptor->release();
            _descriptor = nullptr;
        }
        if (_metalTexture && _ownsTexture) {
            _metalTexture->release();
            _metalTexture = nullptr;
        }
    }

    void MetalTexture::releaseLevelViews()
    {
        for (MTL::Texture* view : _levelViews) {
            if (view) {
                view->release();
            }
        }
        _levelViews.clear();
        _levelViewsOf = nullptr;
    }

    MTL::Texture* MetalTexture::levelView(const uint32_t level)
    {
        if (!_metalTexture || level >= _metalTexture->mipmapLevelCount()) {
            return nullptr;
        }
        if (_levelViewsOf != _metalTexture) {
            releaseLevelViews();
            _levelViewsOf = _metalTexture;
            _levelViews.assign(_metalTexture->mipmapLevelCount(), nullptr);
        }
        if (!_levelViews[level]) {
            _levelViews[level] = _metalTexture->newTextureView(_metalTexture->pixelFormat(), MTL::TextureType2D,
                NS::Range(level, 1), NS::Range(0, 1));
        }
        return _levelViews[level];
    }

    void MetalTexture::setExternalTexture(MTL::Texture* externalTexture)
    {
        if (_metalTexture && _ownsTexture) {
            _metalTexture->release();
        }
        _metalTexture = externalTexture;
        _ownsTexture = false;
    }

    void MetalTexture::create(MetalGraphicsDevice* device)
    {
        assert(_texture->width() > 0 && _texture->height() > 0);

        _descriptor = MTL::TextureDescriptor::alloc()->init();
        _descriptor->setPixelFormat(pixelFormatToMetal(_texture->format()));
        _descriptor->setWidth(_texture->width());
        _descriptor->setHeight(_texture->height());
        _descriptor->setMipmapLevelCount(std::max(1u, _texture->getNumLevels()));
        // Metal rejects render target and write usage on block-compressed formats.
        MTL::TextureUsage usage;
        if (isCompressedPixelFormat(_texture->format())) {
            usage = MTL::TextureUsageShaderRead;
        } else {
            usage = MTL::TextureUsageShaderRead | MTL::TextureUsageRenderTarget;
            if (_texture->storage()) {
                usage = usage | MTL::TextureUsageShaderWrite;
            }
        }
        _descriptor->setUsage(usage);
        // A render target created without host data is PRIVATE (lossless framebuffer
        // compression); everything else shared. AGENTS.md, "A Metal texture is SHARED unless".
        const bool privateStorage = (usage & MTL::TextureUsageRenderTarget) &&
            _texture->renderTargetUse() && !_texture->hasHostData() && !_texture->storage();
        _descriptor->setStorageMode(privateStorage ? MTL::StorageModePrivate : MTL::StorageModeShared);

        if (_texture->samples() > 1) {
            // Multisampled: render target and read usage only, private.
            _descriptor->setTextureType(MTL::TextureType2DMultisample);
            _descriptor->setSampleCount(_texture->samples());
            _descriptor->setMipmapLevelCount(1);
            _descriptor->setUsage(MTL::TextureUsageShaderRead | MTL::TextureUsageRenderTarget);
            _descriptor->setStorageMode(MTL::StorageModePrivate);
        } else if (_texture->isCubemap()) {
            _descriptor->setTextureType(MTL::TextureTypeCube);
        } else if (_texture->isVolume()) {
            _descriptor->setTextureType(MTL::TextureType3D);
            _descriptor->setDepth(_texture->depth());
        } else if (_texture->isArray()) {
            _descriptor->setTextureType(MTL::TextureType2DArray);
            _descriptor->setArrayLength(_texture->getArrayLength());
        }

        _metalTexture = device->raw()->newTexture(_descriptor);
    }

    void MetalTexture::uploadImmediate(GraphicsDevice* device)
    {
        // Recreate the Metal texture when the Texture's dimensions changed (a resize).
        if (_metalTexture &&
            (_metalTexture->width() != _texture->width() ||
             _metalTexture->height() != _texture->height() ||
             (_texture->isVolume() && _metalTexture->depth() != _texture->depth()))) {
            auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(device);
            if (metalDevice) {
                if (_descriptor) { _descriptor->release(); _descriptor = nullptr; }
                _metalTexture->release(); _metalTexture = nullptr;
                create(metalDevice);
                _texture->noteGpuObjectChanged();
            }
            _texture->setNeedsUpload(false);
            _texture->setNeedsMipmapsUpload(false);
            return;
        }

        if (_texture->needsUpload() || _texture->needsMipmapsUpload())
        {
            uploadData(device);
            _texture->setNeedsUpload(false);
            _texture->setNeedsMipmapsUpload(false);
        }
    }

    void MetalTexture::uploadData(GraphicsDevice* device)
    {
        if (!_descriptor || !_metalTexture) {
            spdlog::warn("Texture upload skipped: Metal texture is not initialized");
            return;
        }
        if (!_texture->hasLevels())
        {
            return;
        }

        bool anyUploads = false;
        bool anyLevelMissing = false;
        uint32_t requiredMipLevels = _texture->getNumLevels();

        for (uint32_t mipLevel = 0; mipLevel < requiredMipLevels; mipLevel++)
        {
            auto* mipObject = _texture->getLevel(mipLevel);

            if (mipObject)
            {
                if (_texture->isCubemap())
                {
                    for (uint32_t face = 0; face < 6; face++)
                    {
                        auto* faceSource = _texture->getFaceData(mipLevel, face);
                        if (faceSource)
                        {
                            const auto sourceSize = _texture->getLevelDataSize(mipLevel, face);
                            uploadRawImage(faceSource, sourceSize, mipLevel, face);
                            anyUploads = true;
                        }
                        else
                        {
                            anyLevelMissing = true;
                        }
                    }
                }
                else if (_texture->isVolume())
                {
                    const auto sourceSize = _texture->getLevelDataSize(mipLevel);
                    uploadVolumeData(mipObject, sourceSize, mipLevel);
                    anyUploads = true;
                }
                else if (_texture->isArray())
                {
                    for (uint32_t index = 0; index < _texture->getArrayLength(); index++)
                    {
                        if (auto* arraySource = _texture->getArrayData(mipLevel, index))
                        {
                            const auto sourceSize = _texture->getLevelDataSize(mipLevel, index);
                            uploadRawImage(arraySource, sourceSize, mipLevel, index);
                            anyUploads = true;
                        }
                    }
                }
                else
                {
                    const auto sourceSize = _texture->getLevelDataSize(mipLevel);
                    uploadRawImage(mipObject, sourceSize, mipLevel, 0);
                    anyUploads = true;
                }
            }
            else
            {
                anyLevelMissing = true;
            }
        }

        // Only level 0 supplied for a mipmapped texture: fill the rest with a GPU blit.
        const uint32_t descriptorMipLevels = std::max(1u, static_cast<uint32_t>(_descriptor->mipmapLevelCount()));
        const bool onlyLevel0Present = anyUploads && anyLevelMissing && _texture->getLevel(0) != nullptr;
        const bool mipChainAllocated = descriptorMipLevels > 1;
        // Compressed textures can't be blit-filtered — their mips come from the file.
        if (mipChainAllocated && onlyLevel0Present && !isCompressedPixelFormat(_texture->format())) {
            auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(device);
            if (metalDevice) {
                // In the open buffer, in order with what is encoded; inside a render pass a
                // standalone buffer, committed ahead of it.
                MTL::CommandBuffer* cmdBuffer = metalDevice->openCommandBuffer();
                const bool standalone = cmdBuffer == nullptr;
                if (standalone && metalDevice->commandQueue()) {
                    cmdBuffer = metalDevice->commandQueue()->commandBuffer();
                }
                if (auto* blitEncoder = cmdBuffer ? cmdBuffer->blitCommandEncoder() : nullptr) {
                    blitEncoder->generateMipmaps(_metalTexture);
                    blitEncoder->endEncoding();
                    if (standalone) {
                        cmdBuffer->commit();
                    }
                }
            }
        }
    }

    void MetalTexture::writeRegion(const MTL::Region& region, const uint32_t mipLevel, const NS::UInteger slice,
        const void* data, const NS::UInteger bytesPerRow) const
    {
        if (_metalTexture->storageMode() != MTL::StorageModePrivate) {
            _metalTexture->replaceRegion(region, mipLevel, slice, data, bytesPerRow, 0);
            return;
        }
        // A private texture cannot take replaceRegion: stage and blit, and wait.
        auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(_texture->device());
        MTL::Device* device = metalDevice ? metalDevice->raw() : nullptr;
        MTL::CommandQueue* queue = metalDevice ? metalDevice->commandQueue() : nullptr;
        if (!device || !queue) {
            spdlog::warn("Texture upload skipped: private texture with no device to stage through");
            return;
        }
        // After what has been encoded so far, which may read the texture as it is now.
        metalDevice->flushCommands();
        const size_t size = static_cast<size_t>(bytesPerRow) * region.size.height;
        MTL::Buffer* staging = device->newBuffer(data, size, MTL::ResourceStorageModeShared);
        MTL::CommandBuffer* buffer = staging ? queue->commandBuffer() : nullptr;
        MTL::BlitCommandEncoder* blit = buffer ? buffer->blitCommandEncoder() : nullptr;
        if (!blit) {
            spdlog::warn("Texture upload skipped: could not stage a private texture write");
            if (staging) staging->release();
            return;
        }
        blit->copyFromBuffer(staging, 0, bytesPerRow, size, region.size, _metalTexture, slice, mipLevel, region.origin);
        blit->endEncoding();
        buffer->commit();
        buffer->waitUntilCompleted();
        staging->release();
    }

    void MetalTexture::uploadRawImage(void* imageData, size_t imageDataSize, uint32_t mipLevel, uint32_t index) const
    {
        if (!imageData) {
            return;
        }
        const auto descriptorMipLevels = std::max(1u, static_cast<uint32_t>(_descriptor->mipmapLevelCount()));
        if (mipLevel >= descriptorMipLevels) {
            spdlog::warn("Texture upload skipped: mip level {} out of descriptor range {}", mipLevel, descriptorMipLevels);
            return;
        }

        const auto mipWidth = std::max(1u, static_cast<uint32_t>(_descriptor->width()) >> mipLevel);
        const auto mipHeight = std::max(1u, static_cast<uint32_t>(_descriptor->height()) >> mipLevel);

        const MTL::Region region = MTL::Region(0, 0, 0, mipWidth, mipHeight, 1);
        // 'index' is a cubemap's face (0-5) or an array texture's layer: its slice either way.
        const NS::UInteger slice = (_texture->isCubemap() || _texture->isArray()) ? index : 0;

        // Block-compressed: bytesPerRow spans one row of blocks.
        if (const uint32_t blockSize = compressedPixelFormatBlockSize(_texture->format());
            blockSize > 0) {
            const uint32_t blockWidth =
                compressedPixelFormatBlockWidth(_texture->format());
            const uint32_t blockHeight =
                compressedPixelFormatBlockHeight(_texture->format());
            const uint32_t blocksWide =
                (mipWidth + blockWidth - 1u) / blockWidth;
            const uint32_t blocksHigh =
                (mipHeight + blockHeight - 1u) / blockHeight;
            const size_t expectedSize = static_cast<size_t>(blocksWide) * blocksHigh * blockSize;
            if (imageDataSize > 0 && imageDataSize < expectedSize) {
                spdlog::warn("Compressed texture upload skipped: level data size {} < expected {}",
                    imageDataSize, expectedSize);
                return;
            }
            const NS::UInteger bytesPerRow = static_cast<NS::UInteger>(blocksWide) * blockSize;
            writeRegion(region, mipLevel, slice, imageData, bytesPerRow);
            return;
        }

        const auto bpp = bytesPerPixel(_texture->format());
        const auto expectedSize = static_cast<size_t>(mipWidth) * static_cast<size_t>(mipHeight) * bpp;
        if (imageDataSize > 0 && imageDataSize < expectedSize) {
            spdlog::warn("Texture upload skipped: level data size {} smaller than expected {}", imageDataSize, expectedSize);
            return;
        }

        if (_texture->format() == PixelFormat::PIXELFORMAT_RGB8) {
            // Metal has no RGB8 format: expand to RGBA8.
            const size_t pixelCount = static_cast<size_t>(mipWidth) * static_cast<size_t>(mipHeight);
            std::vector<uint8_t> expanded(pixelCount * 4u);
            const auto* src = static_cast<const uint8_t*>(imageData);
            for (size_t i = 0; i < pixelCount; ++i) {
                const size_t srcOffset = i * 3u;
                const size_t dstOffset = i * 4u;
                expanded[dstOffset + 0u] = src[srcOffset + 0u];
                expanded[dstOffset + 1u] = src[srcOffset + 1u];
                expanded[dstOffset + 2u] = src[srcOffset + 2u];
                expanded[dstOffset + 3u] = 255u;
            }

            const NS::UInteger bytesPerRow = 4u * mipWidth;
            writeRegion(region, mipLevel, slice, expanded.data(), bytesPerRow);
            return;
        }

        const NS::UInteger bytesPerRow = bpp * mipWidth;
        writeRegion(region, mipLevel, slice, imageData, bytesPerRow);
    }

    void MetalTexture::uploadVolumeData(void* imageData, size_t imageDataSize, uint32_t mipLevel) const
    {
        if (!imageData) {
            return;
        }
        const auto descriptorMipLevels = std::max(1u, static_cast<uint32_t>(_descriptor->mipmapLevelCount()));
        if (mipLevel >= descriptorMipLevels) {
            spdlog::warn("Volume texture upload skipped: mip level {} out of descriptor range {}", mipLevel, descriptorMipLevels);
            return;
        }

        const auto mipWidth  = std::max(1u, static_cast<uint32_t>(_descriptor->width()) >> mipLevel);
        const auto mipHeight = std::max(1u, static_cast<uint32_t>(_descriptor->height()) >> mipLevel);
        const auto mipDepth  = std::max(1u, static_cast<uint32_t>(_descriptor->depth()) >> mipLevel);
        const auto bpp = bytesPerPixel(_texture->format());

        const auto expectedSize = static_cast<size_t>(mipWidth) * mipHeight * mipDepth * bpp;
        if (imageDataSize > 0 && imageDataSize < expectedSize) {
            spdlog::warn("Volume texture upload skipped: data size {} < expected {}", imageDataSize, expectedSize);
            return;
        }

        const MTL::Region region = MTL::Region(0, 0, 0, mipWidth, mipHeight, mipDepth);
        const NS::UInteger bytesPerRow   = static_cast<NS::UInteger>(bpp) * mipWidth;
        const NS::UInteger bytesPerImage = bytesPerRow * mipHeight;

        _metalTexture->replaceRegion(region, mipLevel, 0, imageData, bytesPerRow, bytesPerImage);
    }

    void MetalTexture::propertyChanged(uint32_t /*flag*/)
    {
        for (auto* sampler : _samplers) {
            sampler->release();
        }
        _samplers.clear();
    }

    bool MetalTexture::read(GraphicsDevice* device, const TextureReadRegion& region,
        uint8_t* out, const size_t outSize)
    {
        auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(device);
        if (!metalDevice || !_metalTexture) {
            return false;
        }
        // Commit what the frame has encoded first, or the read misses it (inside an open render
        // pass nothing can be committed).
        metalDevice->flushCommands();
        return readMetalTexture(metalDevice->raw(), metalDevice->commandQueue(),
            _metalTexture, region, pixelFormatBytesPerPixel(_texture->format()),
            out, outSize);
    }

    bool MetalTexture::readAsync(GraphicsDevice* device, const TextureReadRegion& region,
        TextureReadCallback callback)
    {
        auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(device);
        const uint32_t bytesPerPixel = pixelFormatBytesPerPixel(_texture->format());
        if (!metalDevice || !_metalTexture || bytesPerPixel == 0) {
            return false;
        }
        metalDevice->queueReadback(_metalTexture, region, bytesPerPixel, std::move(callback));
        return true;
    }

    bool MetalTexture::copyFrom(GraphicsDevice* device, HardwareTexture& source,
        const TextureCopyRegion& region)
    {
        auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(device);
        auto* metalSource = dynamic_cast<MetalTexture*>(&source);
        if (!metalDevice || !metalSource || !metalSource->_metalTexture || !_metalTexture) {
            return false;
        }
        return metalDevice->encodeTextureCopy(metalSource->_metalTexture, _metalTexture, region);
    }

    bool MetalTexture::write(GraphicsDevice* device, const std::span<const TextureWriteRegion> regions,
        const size_t bytesPerPixel)
    {
        auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(device);
        return metalDevice && metalDevice->encodeTextureWrite(_metalTexture, regions, bytesPerPixel);
    }
}

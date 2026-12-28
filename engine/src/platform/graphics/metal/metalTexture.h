// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.08.2025
//
#pragma once

#include "metalGraphicsDevice.h"
#include "Metal/Metal.hpp"
#include "platform/graphics/texture.h"

namespace visutwin::canvas::gpu
{
    /**
     * Copies a rectangle of any Metal texture (the drawable included) into `out`, tightly packed
     * at `bytesPerPixel`, blocking. Always staged: `getBytes` on a private texture does not fail,
     * it returns a plausible wrong image.
     */
    bool readMetalTexture(MTL::Device* device, MTL::CommandQueue* queue,
        MTL::Texture* source, const TextureReadRegion& region,
        uint32_t bytesPerPixel, uint8_t* out, size_t outSize);

    /// Encodes the copy of `region` into `destination` at offset 0, rows `rowPitch` apart and a
    /// volume's slices packed one after another.
    void encodeTextureToBuffer(MTL::BlitCommandEncoder* blit, MTL::Texture* source,
        const TextureReadRegion& region, size_t rowPitch, MTL::Buffer* destination);

    /// Metal texture over an MTL::Texture.
    class MetalTexture : public HardwareTexture {
    public:
        explicit MetalTexture(Texture* texture);

        ~MetalTexture();

        void create(MetalGraphicsDevice* device);

        [[nodiscard]] MTL::Texture* raw() const { return _metalTexture; }

        /// A 2D view of one mip level (slice 0) of raw(), made on first use and remade when the
        /// texture is: a compute kernel's storage write to that level.
        MTL::Texture* levelView(uint32_t level);

        /// Replaces the Metal texture with one this object does not own (a stream's frame, an XR
        /// swapchain image): the caller keeps it alive.
        void setExternalTexture(MTL::Texture* externalTexture);

        void uploadImmediate(GraphicsDevice* device) override;

        void propertyChanged(uint32_t flag) override;

        bool read(GraphicsDevice* device, const TextureReadRegion& region,
            uint8_t* out, size_t outSize) override;

        bool readAsync(GraphicsDevice* device, const TextureReadRegion& region,
            TextureReadCallback callback) override;

        bool copyFrom(GraphicsDevice* device, HardwareTexture& source,
            const TextureCopyRegion& region) override;
        bool write(GraphicsDevice* device, std::span<const TextureWriteRegion> regions,
            size_t bytesPerPixel) override;

        void uploadData(GraphicsDevice* device);

    private:
        void uploadRawImage(void* imageData, size_t imageDataSize, uint32_t mipLevel, uint32_t index) const;
        /// replaceRegion for a shared texture, a staged blit for a private one.
        void writeRegion(const MTL::Region& region, uint32_t mipLevel, NS::UInteger slice,
            const void* data, NS::UInteger bytesPerRow) const;
        void uploadVolumeData(void* imageData, size_t imageDataSize, uint32_t mipLevel) const;

        Texture* _texture = nullptr;

        MTL::Texture* _metalTexture = nullptr;
        bool _ownsTexture = true;  ///< false after setExternalTexture()

        MTL::TextureDescriptor* _descriptor = nullptr;

        std::vector<MTL::SamplerState*> _samplers;

        void releaseLevelViews();
        std::vector<MTL::Texture*> _levelViews;
        // The texture the level views were made from.
        MTL::Texture* _levelViewsOf = nullptr;
    };
}

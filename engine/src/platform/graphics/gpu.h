// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.09.2025
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Texture;
}

namespace visutwin::canvas::gpu
{
    /// A non-blocking readback's pixels, tightly packed, valid during the call only.
    using TextureReadCallback = std::function<void(const uint8_t* data, size_t size)>;

    /// The rectangle of one mip level and one face a readback covers.
    struct TextureReadRegion
    {
        uint32_t x = 0;
        uint32_t y = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t mipLevel = 0;
        // A cubemap face or an array layer; a volume's FIRST depth slice.
        uint32_t face = 0;
        // Volume slices read from `face` on; 1 for any other texture.
        uint32_t depth = 1;
    };

    // A width x height block from the source level at (sourceX, sourceY) to the destination
    // level at (destX, destY), on the same face, layer or volume slices.
    struct TextureCopyRegion
    {
        uint32_t sourceX = 0;
        uint32_t sourceY = 0;
        uint32_t destX = 0;
        uint32_t destY = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t sourceMipLevel = 0;
        uint32_t destMipLevel = 0;
        // A face or layer; a volume's first depth slice, the same on both sides.
        uint32_t face = 0;
        // Volume slices copied from `face` on; 1 for any other texture.
        uint32_t depth = 1;
    };

    /// Host data for a block of one mip level, rows and slices tightly packed.
    struct TextureWriteRegion
    {
        const void* data = nullptr;
        uint32_t x = 0;
        uint32_t y = 0;
        uint32_t z = 0;         // of a volume
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t depth = 1;
        uint32_t mipLevel = 0;
        uint32_t face = 0;      // a face or layer
    };

    class HardwareTexture
    {
    public:
        virtual ~HardwareTexture() = default;

        HardwareTexture() = default;
        // Owns native GPU handles.
        HardwareTexture(const HardwareTexture&) = delete;
        HardwareTexture& operator=(const HardwareTexture&) = delete;

        virtual void uploadImmediate(GraphicsDevice* device) = 0;

        virtual void propertyChanged(uint32_t flag) = 0;

        /**
         * Copies `region` into `out` through STAGING and blocks; call it via Texture::read. Read
         * directly, a device-private or transfer-unfriendly texture returns plausible garbage,
         * not an error. False when the backend cannot, leaving `out` untouched.
         */
        virtual bool read(GraphicsDevice* device, const TextureReadRegion& region,
            uint8_t* out, size_t outSize)
        {
            (void)device; (void)region; (void)out; (void)outSize;
            return false;
        }

        /**
         * A non-blocking read, staged at the end of the frame and delivered on the device's
         * thread at a later frame start. False when the backend cannot.
         */
        virtual bool readAsync(GraphicsDevice* /*device*/, const TextureReadRegion& /*region*/,
            TextureReadCallback /*callback*/)
        {
            return false;
        }

        /// Copies `region` of a same-format texture of this backend; call it via Texture::copy.
        virtual bool copyFrom(GraphicsDevice* /*device*/, HardwareTexture& /*source*/,
            const TextureCopyRegion& /*region*/)
        {
            return false;
        }

        /// Copies the regions' data (`bytesPerPixel` a texel) and queues the write; call it via
        /// Texture::write.
        virtual bool write(GraphicsDevice* /*device*/, std::span<const TextureWriteRegion> /*regions*/,
            size_t /*bytesPerPixel*/)
        {
            return false;
        }
    };

    /// GPU buffer object; backends provide allocation and upload.
    class HardwareBuffer
    {
    public:
        virtual ~HardwareBuffer() = default;

        HardwareBuffer() = default;
        // Owns native GPU handles.
        HardwareBuffer(const HardwareBuffer&) = delete;
        HardwareBuffer& operator=(const HardwareBuffer&) = delete;

        virtual void upload(GraphicsDevice* device, const void* data, size_t size) = 0;

        /// MTL::Buffer*, VkBuffer, ...
        virtual void* nativeHandle() const = 0;
    };
}

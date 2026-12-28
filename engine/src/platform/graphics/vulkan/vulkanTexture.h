// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Vulkan texture implementation — VkImage + VkImageView + VkSampler.
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <memory>
#include <vector>
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include "platform/graphics/gpu.h"
#include "platform/graphics/constants.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Texture;
    class VulkanGraphicsDevice;
}

namespace visutwin::canvas::gpu
{
    class VulkanTexture : public HardwareTexture
    {
    public:
        explicit VulkanTexture(Texture* owner);
        ~VulkanTexture() override;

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

        /// Records `region` into `buffer` (tightly packed), handing the subresource back in the
        /// layout it was found in: a non-blocking read's copy, at frame end.
        void recordCopyToBuffer(VkCommandBuffer cmd, const TextureReadRegion& region, VkBuffer buffer);
        [[nodiscard]] PixelFormat ownerFormat() const;

        [[nodiscard]] VkImage image() const { return _image; }
        [[nodiscard]] VkImageView imageView() const { return _imageView; }
        /// A 2D view of one mip level (layer 0), made on first use and kept with the image: a
        /// compute kernel's storage write to that level.
        VkImageView levelView(uint32_t level);
        [[nodiscard]] VkSampler sampler() const { return _sampler; }
        [[nodiscard]] VkFormat format() const { return _format; }
        [[nodiscard]] VkImageAspectFlags aspect() const { return _aspect; }
        [[nodiscard]] bool isDepth() const { return (_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0; }
        [[nodiscard]] uint32_t arrayLayers() const { return _arrayLayers; }
        /// A 3D image: its depth slices are not array layers (it has one), but its z range.
        [[nodiscard]] bool isVolume() const;
        [[nodiscard]] uint32_t mipLevels() const { return _mipLevels; }
        [[nodiscard]] bool supportsColorAttachment() const {
            return _supportsColorAttachment;
        }

        [[nodiscard]] VkImageLayout layout(uint32_t mipLevel, uint32_t arrayLayer) const;
        void transitionLayout(VkCommandBuffer commandBuffer, VkImageLayout newLayout,
            uint32_t baseMipLevel = 0, uint32_t levelCount = VK_REMAINING_MIP_LEVELS,
            uint32_t baseArrayLayer = 0, uint32_t layerCount = VK_REMAINING_ARRAY_LAYERS);
        /// Wraps an image something else owns (an OpenXR swapchain image; one level, one layer,
        /// colour), viewed as `viewFormat`, never destroyed here. `layout` is its current layout.
        /// A render target already over the texture must refresh its attachments afterwards.
        bool adoptExternalImage(VulkanGraphicsDevice* device, VkImage image, VkFormat viewFormat,
            VkImageLayout layout);
        /// Tells the layout tracker what layout an adopted image is in, after its owner had
        /// it (a swapchain image as it is acquired).
        void noteExternalLayout(VkImageLayout layout);
        [[nodiscard]] bool externalImage() const { return _externalImage; }

        Texture* owner() const { return _owner; }
        bool generateMipmaps(VkCommandBuffer commandBuffer,
            uint32_t baseArrayLayer = 0,
            uint32_t layerCount = VK_REMAINING_ARRAY_LAYERS);

    private:
        [[nodiscard]] bool createSampler(
            VulkanGraphicsDevice* device, VkSampler& sampler) const;
        void destroySampler();

        // uploadImmediate's stages, in order. A bool stage returns false, having logged and
        // cleaned up, when the upload has to stop.

        /// Destroys the image, view and sampler once the frames in flight are done with them.
        void retireImage();
        /// The VkFormat and aspect for the owner's pixel format, with a depth
        /// fallback where the device lacks the exact format.
        [[nodiscard]] bool resolveFormat(VulkanGraphicsDevice* device);
        /// Layer and mip counts, and what the format supports.
        void resolveLevelsAndCapabilities(VulkanGraphicsDevice* device);
        [[nodiscard]] bool ownerHasHigherMipLevels() const;
        [[nodiscard]] bool createImage(VulkanGraphicsDevice* device);
        [[nodiscard]] bool createImageView();
        /// Destroys the sampler, view and image at once, for an upload that failed
        /// before anything was recorded against them.
        void releaseImageResources();

        Texture* _owner = nullptr;
        // Defers destruction past the frames in flight.
        VulkanGraphicsDevice* _deviceRef = nullptr;
        std::weak_ptr<bool> _deviceAlive;
        VkDevice _vkDevice = VK_NULL_HANDLE;
        VmaAllocator _allocator = VK_NULL_HANDLE;
        VkImage _image = VK_NULL_HANDLE;
        VmaAllocation _allocation = VK_NULL_HANDLE;
        // The image belongs to something else: its view and sampler are this texture's, the
        // image is never destroyed here.
        bool _externalImage = false;
        VkImageView _imageView = VK_NULL_HANDLE;
        std::vector<VkImageView> _levelViews;
        VkSampler _sampler = VK_NULL_HANDLE;
        VkFormat _format = VK_FORMAT_UNDEFINED;
        VkImageAspectFlags _aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        uint32_t _arrayLayers = 1;
        uint32_t _mipLevels = 1;
        bool _supportsLinearBlit = false;
        bool _supportsLinearSampling = false;
        bool _supportsColorAttachment = false;
        std::vector<VkImageLayout> _subresourceLayouts;

        // What the current image was created as. A re-upload of the same shape writes into it
        // rather than replacing it, so the views a render target holds stay valid.
        struct ImageShape
        {
            VkFormat format = VK_FORMAT_UNDEFINED;
            uint32_t width = 0;
            uint32_t height = 0;
            uint32_t depth = 0;
            uint32_t mipLevels = 0;
            uint32_t arrayLayers = 0;
            bool cubemap = false;
            bool volume = false;
            bool operator==(const ImageShape&) const = default;
        };
        [[nodiscard]] ImageShape currentShape() const;
        ImageShape _imageShape;
    };
}

#endif // VISUTWIN_HAS_VULKAN

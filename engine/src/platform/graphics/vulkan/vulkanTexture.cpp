// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//

#ifdef VISUTWIN_HAS_VULKAN

#include "vulkanTexture.h"
#include "vulkanGraphicsDevice.h"
#include "vulkanUtils.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <vector>
#include "platform/graphics/texture.h"
#include "platform/graphics/textureSamplerState.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas::gpu
{
    namespace
    {
        // Every aspect the format owns: a depth-stencil image keeps both for its transitions.
        VkImageAspectFlags aspectForFormat(VkFormat fmt)
        {
            switch (fmt) {
            case VK_FORMAT_D16_UNORM:
            case VK_FORMAT_D32_SFLOAT:
            case VK_FORMAT_X8_D24_UNORM_PACK32:
                return VK_IMAGE_ASPECT_DEPTH_BIT;
            case VK_FORMAT_D24_UNORM_S8_UINT:
            case VK_FORMAT_D32_SFLOAT_S8_UINT:
            case VK_FORMAT_D16_UNORM_S8_UINT:
                return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
            default:
                return VK_IMAGE_ASPECT_COLOR_BIT;
            }
        }

    }

    VulkanTexture::VulkanTexture(Texture* owner)
        : _owner(owner)
    {
    }

    VulkanTexture::~VulkanTexture()
    {
        // The device is gone and its child objects with it.
        if (_deviceRef && _deviceAlive.expired()) {
            return;
        }

        // Deferred: a frame in flight may still reference these. A queued read is cancelled.
        if (_deviceRef) {
            _deviceRef->cancelReadbacks(this);
            _deviceRef->deferDestroy(
                [vkDevice = _vkDevice, allocator = _allocator, image = _externalImage ? VkImage{VK_NULL_HANDLE} : _image,
                 allocation = _allocation, view = _imageView, sampler = _sampler, levelViews = _levelViews] {
                    if (vkDevice != VK_NULL_HANDLE) {
                        if (sampler != VK_NULL_HANDLE) vkDestroySampler(vkDevice, sampler, nullptr);
                        if (view != VK_NULL_HANDLE) vkDestroyImageView(vkDevice, view, nullptr);
                        for (VkImageView levelView : levelViews) {
                            if (levelView != VK_NULL_HANDLE) vkDestroyImageView(vkDevice, levelView, nullptr);
                        }
                    }
                    if (allocator != VK_NULL_HANDLE && image != VK_NULL_HANDLE) {
                        vmaDestroyImage(allocator, image, allocation);
                    }
                });
            return;
        }

        if (_vkDevice != VK_NULL_HANDLE) {
            destroySampler();
            if (_imageView != VK_NULL_HANDLE) {
                vkDestroyImageView(_vkDevice, _imageView, nullptr);
                _imageView = VK_NULL_HANDLE;
            }
            for (VkImageView levelView : _levelViews) {
                if (levelView != VK_NULL_HANDLE) vkDestroyImageView(_vkDevice, levelView, nullptr);
            }
            _levelViews.clear();
        }
        if (_allocator != VK_NULL_HANDLE && _image != VK_NULL_HANDLE && !_externalImage) {
            vmaDestroyImage(_allocator, _image, _allocation);
            _image = VK_NULL_HANDLE;
            _allocation = VK_NULL_HANDLE;
        }
    }

    namespace
    {
        /// One subresource of host data to copy into the image.
        struct SubresourceUpload
        {
            const void* data = nullptr;
            size_t size = 0;
            uint32_t mipLevel = 0;
            uint32_t layer = 0;
            uint32_t width = 1;
            uint32_t height = 1;
            uint32_t depth = 1;
            VkOffset3D at{0, 0, 0};
        };

        /// The host data a texture carries, laid out for one staging buffer.
        struct HostUploads
        {
            std::vector<SubresourceUpload> uploads;
            // Bytes the staging buffer needs, each upload aligned (alignCopy).
            size_t totalSize = 0;
            bool allBaseLayersPresent = false;
            bool hasExplicitHigherMips = false;
        };

        /// Of the staging buffer's copies: a multiple of 4 and of every texel size.
        size_t alignCopy(const size_t value)
        {
            return (value + 15u) & ~size_t(15u);
        }

        /// The size one mip level of the owner's format needs, block-rounded when the
        /// format is compressed.
        size_t expectedLevelSize(const PixelFormat pixelFormat, const uint32_t mipWidth, const uint32_t mipHeight)
        {
            if (isCompressedPixelFormat(pixelFormat)) {
                const uint32_t blockWidth = compressedPixelFormatBlockWidth(pixelFormat);
                const uint32_t blockHeight = compressedPixelFormatBlockHeight(pixelFormat);
                return static_cast<size_t>((mipWidth + blockWidth - 1) / blockWidth) *
                    ((mipHeight + blockHeight - 1) / blockHeight) * compressedPixelFormatBlockSize(pixelFormat);
            }
            return static_cast<size_t>(mipWidth) * mipHeight * pixelFormatBytesPerPixel(pixelFormat);
        }

        /// Every subresource the owner holds host data for. A depth texture never
        /// carries any. A level shorter than its format needs is reported and skipped.
        HostUploads collectHostUploads(const Texture& owner, const bool isDepth,
            const uint32_t arrayLayers, const uint32_t mipLevels)
        {
            HostUploads result;
            result.allBaseLayersPresent = !isDepth;
            if (isDepth) {
                return result;
            }

            const PixelFormat pixelFormat = owner.format();
            const uint32_t width = owner.width();
            const uint32_t height = owner.height();
            for (uint32_t layer = 0; layer < arrayLayers; ++layer) {
                bool basePresent = false;
                for (uint32_t mip = 0; mip < mipLevels; ++mip) {
                    const void* source = owner.getLevel(mip, layer);
                    const size_t sourceSize = owner.getLevelDataSize(mip, layer);
                    if (!source || sourceSize == 0) {
                        continue;
                    }

                    const uint32_t mipWidth = std::max(width >> mip, 1u);
                    const uint32_t mipHeight = std::max(height >> mip, 1u);
                    // A volume's level holds all its depth slices, one after another.
                    const uint32_t mipDepth = owner.levelDepth(mip);
                    const size_t expectedSize = expectedLevelSize(pixelFormat, mipWidth, mipHeight) * mipDepth;
                    if (expectedSize == 0 || sourceSize < expectedSize) {
                        spdlog::error(
                            "VulkanTexture: subresource face={} mip={} has {} bytes, expected at least {}",
                            layer, mip, sourceSize, expectedSize);
                        continue;
                    }

                    result.totalSize = alignCopy(result.totalSize);
                    result.uploads.push_back({source, expectedSize, mip, layer, mipWidth, mipHeight, mipDepth});
                    result.totalSize += expectedSize;
                    basePresent |= mip == 0;
                    result.hasExplicitHigherMips |= mip > 0;
                }
                result.allBaseLayersPresent &= basePresent;
            }
            return result;
        }

        /// A filled staging buffer and the copy regions that read it.
        struct StagedUploads
        {
            VkBuffer buffer = VK_NULL_HANDLE;
            VmaAllocation allocation = VK_NULL_HANDLE;
            std::vector<VkBufferImageCopy> regions;
        };

        /// Copies the host data into a new CPU-visible staging buffer. Nothing is left
        /// allocated when it fails.
        std::optional<StagedUploads> stageHostUploads(VmaAllocator allocator, const VkImageAspectFlags aspect,
            const HostUploads& host)
        {
            StagedUploads staged;
            VkBufferCreateInfo stagingInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            stagingInfo.size = host.totalSize;
            stagingInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            VmaAllocationCreateInfo stagingAllocInfo{};
            stagingAllocInfo.usage = VMA_MEMORY_USAGE_CPU_ONLY;
            if (vmaCreateBuffer(allocator, &stagingInfo, &stagingAllocInfo,
                    &staged.buffer, &staged.allocation, nullptr) != VK_SUCCESS) {
                spdlog::error("VulkanTexture: failed to allocate {}-byte staging buffer", host.totalSize);
                return std::nullopt;
            }

            void* mapped = nullptr;
            if (vmaMapMemory(allocator, staged.allocation, &mapped) != VK_SUCCESS) {
                spdlog::error("VulkanTexture: failed to map staging buffer");
                vmaDestroyBuffer(allocator, staged.buffer, staged.allocation);
                return std::nullopt;
            }
            staged.regions.reserve(host.uploads.size());
            size_t offset = 0;
            for (const auto& upload : host.uploads) {
                offset = alignCopy(offset);
                memcpy(static_cast<uint8_t*>(mapped) + offset, upload.data, upload.size);

                VkBufferImageCopy region{};
                region.bufferOffset = offset;
                region.imageSubresource = {aspect, upload.mipLevel, upload.layer, 1};
                region.imageOffset = upload.at;
                region.imageExtent = {upload.width, upload.height, upload.depth};
                staged.regions.push_back(region);

                offset += upload.size;
            }
            vmaUnmapMemory(allocator, staged.allocation);
            return staged;
        }

        /// What the recorded upload works on, captured by value: the commands run
        /// later, when the device flushes its upload queue.
        struct UploadTarget
        {
            VkImage image = VK_NULL_HANDLE;
            VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
            uint32_t mipLevels = 1;
            uint32_t arrayLayers = 1;
            uint32_t width = 1;
            uint32_t height = 1;
            // A volume's depth, halved with the width and height down the chain; 1 otherwise.
            uint32_t depth = 1;
            bool volume = false;
            // See mipLevelBlit.
            bool sourceZByDestinationDepth = false;
            // Written over an image that frames already submitted may still be reading: the
            // upload then waits for every earlier command before it discards the contents.
            bool reused = false;
            // Only parts are written: the rest keeps its texels (and with them its layout).
            bool partial = false;

            /// A volume's barrier names VK_REMAINING_ARRAY_LAYERS (a count of 1 changes meaning
            /// under maintenance9).
            uint32_t barrierLayers() const { return volume ? VK_REMAINING_ARRAY_LAYERS : arrayLayers; }
        };

        /// The blit that filters mip `level` from `level - 1`, halving a volume's depth too.
        /// `sourceZByDestinationDepth` gives the source z in destination-depth units, for
        /// MoltenVK, which places it that way.
        VkImageBlit mipLevelBlit(const VkImageAspectFlags aspect, const uint32_t level,
            const uint32_t baseLayer, const uint32_t layerCount, const int32_t width, const int32_t height,
            const int32_t depth, const int32_t nextWidth, const int32_t nextHeight, const int32_t nextDepth,
            const bool sourceZByDestinationDepth)
        {
            VkImageBlit blit{};
            blit.srcSubresource = {aspect, level - 1, baseLayer, layerCount};
            blit.srcOffsets[1] = {width, height, sourceZByDestinationDepth ? nextDepth : depth};
            blit.dstSubresource = {aspect, level, baseLayer, layerCount};
            blit.dstOffsets[1] = {nextWidth, nextHeight, nextDepth};
            return blit;
        }

        /// Fills levels 1..n-1 from level 0 by successive linear blits, leaving the
        /// whole chain in SHADER_READ_ONLY. Level 0 enters in TRANSFER_DST.
        void recordMipChainBlits(VkCommandBuffer cmd, const UploadTarget& target)
        {
            int32_t mipW = static_cast<int32_t>(target.width);
            int32_t mipH = static_cast<int32_t>(target.height);
            int32_t mipD = static_cast<int32_t>(target.depth);
            for (uint32_t level = 1; level < target.mipLevels; ++level) {
                vulkanTransitionImageLayout(cmd, target.image,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    target.aspect, level - 1, 1, 0, target.barrierLayers());

                const int32_t nextW = std::max(mipW / 2, 1);
                const int32_t nextH = std::max(mipH / 2, 1);
                const int32_t nextD = std::max(mipD / 2, 1);

                const VkImageBlit blit = mipLevelBlit(target.aspect, level, 0, target.arrayLayers, mipW, mipH,
                    mipD, nextW, nextH, nextD, target.volume && target.sourceZByDestinationDepth);
                vkCmdBlitImage(cmd,
                    target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    1, &blit, VK_FILTER_LINEAR);

                mipW = nextW;
                mipH = nextH;
                mipD = nextD;
            }

            vulkanTransitionImageLayout(cmd, target.image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                target.aspect, 0, target.mipLevels - 1, 0, target.barrierLayers());
            vulkanTransitionImageLayout(cmd, target.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                target.aspect, target.mipLevels - 1, 1, 0, target.barrierLayers());
        }

        /// Copies the staged data into the image, generates the remaining mips when
        /// asked, and leaves every subresource in SHADER_READ_ONLY.
        void recordStagedUpload(VkCommandBuffer cmd, const UploadTarget& target, VkBuffer stagingBuffer,
            const std::vector<VkBufferImageCopy>& regions, const bool generateMips)
        {
            if (target.reused) {
                VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
                barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                barrier.srcAccessMask = VK_ACCESS_2_NONE;
                barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                barrier.oldLayout = target.partial ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
                barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image = target.image;
                barrier.subresourceRange = {target.aspect, 0, target.mipLevels, 0, target.barrierLayers()};
                VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dependency.imageMemoryBarrierCount = 1;
                dependency.pImageMemoryBarriers = &barrier;
                vkCmdPipelineBarrier2(cmd, &dependency);
            } else {
                vulkanTransitionImageLayout(cmd, target.image,
                    VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    target.aspect, 0, target.mipLevels, 0, target.barrierLayers());
            }

            vkCmdCopyBufferToImage(cmd, stagingBuffer, target.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                static_cast<uint32_t>(regions.size()), regions.data());

            if (generateMips) {
                recordMipChainBlits(cmd, target);
            } else {
                vulkanTransitionImageLayout(cmd, target.image,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    target.aspect, 0, target.mipLevels, 0, target.barrierLayers());
            }
        }
    }

    void VulkanTexture::uploadImmediate(GraphicsDevice* device)
    {
        auto* vkDev = static_cast<VulkanGraphicsDevice*>(device);
        _deviceRef = vkDev;
        _deviceAlive = vkDev->aliveToken();
        _vkDevice = vkDev->device();
        _allocator = vkDev->vmaAllocator();

        // A re-upload of a colour image of the same shape writes into the image it has: a
        // render target over this texture holds views of it, which a new image would leave
        // dangling. Anything else replaces the image.
        const VkImage previous = _image;
        if (!resolveFormat(vkDev)) {
            retireImage();
            return;
        }
        resolveLevelsAndCapabilities(vkDev);
        const bool reuse = previous != VK_NULL_HANDLE && !isDepth() && currentShape() == _imageShape;
        if (!reuse) {
            retireImage();
            if (!createImage(vkDev) || !createImageView()) {
                return;
            }
            // Sampler — only meaningful for color textures, but harmless on depth.
            if (!createSampler(vkDev, _sampler)) {
                releaseImageResources();
                return;
            }
            _owner->noteGpuObjectChanged();
            _imageShape = currentShape();
        }

        UploadTarget target{_image, _aspect, _mipLevels, _arrayLayers, _owner->width(), _owner->height(),
            _owner->levelDepth(0), _owner->isVolume(), vkDev->volumeBlitSourceZByDestinationDepth()};
        target.reused = reuse;
        const HostUploads host = collectHostUploads(*_owner, isDepth(), _arrayLayers, _mipLevels);
        if (!host.uploads.empty()) {
            auto staged = stageHostUploads(_allocator, _aspect, host);
            if (!staged) {
                releaseImageResources();
                return;
            }
            // Mips are generated only when level 0 of every layer arrived and no
            // higher level did: explicit higher levels are the owner's own chain.
            const bool generateMips = _supportsLinearBlit && _mipLevels > 1 &&
                host.allBaseLayersPresent && !host.hasExplicitHigherMips;
            vkDev->enqueueUpload(
                [target, stagingBuffer = staged->buffer, regions = std::move(staged->regions),
                 generateMips](VkCommandBuffer cmd) {
                    recordStagedUpload(cmd, target, stagingBuffer, regions, generateMips);
                },
                [allocator = _allocator, stagingBuffer = staged->buffer, stagingAlloc = staged->allocation] {
                    vmaDestroyBuffer(allocator, stagingBuffer, stagingAlloc);
                });
        } else if (!reuse) {
            // No host data, but the image needs a defined layout before anything samples it.
            vkDev->enqueueUpload([target](VkCommandBuffer cmd) {
                vulkanTransitionImageLayout(cmd, target.image,
                    VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    target.aspect, 0, target.mipLevels, 0, target.barrierLayers());
            });
        }
        // A reused image given nothing to upload keeps its layouts as they are.
        if (!reuse || !host.uploads.empty()) {
            std::fill(_subresourceLayouts.begin(), _subresourceLayouts.end(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    }

    VulkanTexture::ImageShape VulkanTexture::currentShape() const
    {
        return {_format, _owner->width(), _owner->height(), _owner->levelDepth(0), _mipLevels, _arrayLayers,
            _owner->isCubemap(), _owner->isVolume()};
    }

    void VulkanTexture::retireImage()
    {
        // Destroyed once the frames in flight that may reference it have completed.
        if (_image == VK_NULL_HANDLE) {
            return;
        }
        _deviceRef->deferDestroy(
            [vkDevice = _vkDevice, allocator = _allocator, external = _externalImage,
             oldImage = _image, oldAllocation = _allocation, oldView = _imageView, oldSampler = _sampler,
             oldLevelViews = _levelViews] {
                if (oldSampler != VK_NULL_HANDLE)
                    vkDestroySampler(vkDevice, oldSampler, nullptr);
                if (oldView != VK_NULL_HANDLE)
                    vkDestroyImageView(vkDevice, oldView, nullptr);
                for (VkImageView levelView : oldLevelViews) {
                    if (levelView != VK_NULL_HANDLE) vkDestroyImageView(vkDevice, levelView, nullptr);
                }
                if (!external) {
                    vmaDestroyImage(allocator, oldImage, oldAllocation);
                }
            });
        _externalImage = false;
        _image = VK_NULL_HANDLE;
        _allocation = VK_NULL_HANDLE;
        _imageView = VK_NULL_HANDLE;
        _levelViews.clear();
        _sampler = VK_NULL_HANDLE;
    }

    bool VulkanTexture::resolveFormat(VulkanGraphicsDevice* device)
    {
        _format = vulkanMapPixelFormat(_owner->format());
        if (_format == VK_FORMAT_UNDEFINED) {
            spdlog::error("VulkanTexture: pixel format {} has no Vulkan mapping",
                static_cast<uint32_t>(_owner->format()));
            return false;
        }
        if (_format == VK_FORMAT_D24_UNORM_S8_UINT) {
            // Not supported by MoltenVK on Apple GPUs — probe for a fallback.
            _format = vulkanSupportedDepthStencilFormat(device->physicalDevice());
        } else if (_format == VK_FORMAT_D32_SFLOAT ||
                   _format == VK_FORMAT_D16_UNORM) {
            VkFormatProperties depthProperties{};
            vkGetPhysicalDeviceFormatProperties(
                device->physicalDevice(), _format, &depthProperties);
            if (!(depthProperties.optimalTilingFeatures &
                  VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
                _format = vulkanSupportedDepthFormat(device->physicalDevice());
            }
        }
        if (_format == VK_FORMAT_UNDEFINED) {
            spdlog::error(
                "VulkanTexture: no supported Vulkan format for pixel format {}",
                static_cast<uint32_t>(_owner->format()));
            return false;
        }
        _aspect = aspectForFormat(_format);
        return true;
    }

    bool VulkanTexture::ownerHasHigherMipLevels() const
    {
        for (uint32_t layer = 0; layer < _arrayLayers; ++layer) {
            for (uint32_t mip = 1; mip < _mipLevels; ++mip) {
                if (_owner->getLevel(mip, layer) != nullptr && _owner->getLevelDataSize(mip, layer) != 0) {
                    return true;
                }
            }
        }
        return false;
    }

    void VulkanTexture::resolveLevelsAndCapabilities(VulkanGraphicsDevice* device)
    {
        _arrayLayers = _owner->isCubemap()
            ? 6u
            : std::max(1u, _owner->getArrayLength());
        _mipLevels = std::max(1u, _owner->getNumLevels());

        VkFormatProperties formatProperties{};
        vkGetPhysicalDeviceFormatProperties(
            device->physicalDevice(), _format, &formatProperties);
        const auto optimalFeatures = formatProperties.optimalTilingFeatures;
        constexpr VkFormatFeatureFlags kLinearBlitFeatures = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
            VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        _supportsLinearSampling =
            (optimalFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
        _supportsLinearBlit = !isDepth() &&
            !isCompressedPixelFormat(_owner->format()) &&
            (optimalFeatures & kLinearBlitFeatures) == kLinearBlitFeatures;
        _supportsColorAttachment = !isDepth() &&
            (optimalFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);

        // A chain this format cannot blit is kept only when the owner supplies it.
        if (_mipLevels > 1 && !_supportsLinearBlit && !ownerHasHigherMipLevels()) {
            spdlog::warn(
                "VulkanTexture: format {} cannot generate mipmaps; using level 0 only",
                static_cast<int>(_format));
            _mipLevels = 1;
        }
    }

    bool VulkanTexture::createImage(VulkanGraphicsDevice* device)
    {
        const uint32_t width = _owner->width();
        const uint32_t height = _owner->height();
        const bool isCubemap = _owner->isCubemap();
        const bool volume = _owner->isVolume();
        const uint32_t depth = _owner->levelDepth(0);
        const VkImageType imageType = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
        VkImageCreateFlags imageFlags = isCubemap
            ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;

        VkImageUsageFlags imageUsage = VK_IMAGE_USAGE_SAMPLED_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        VkFormatFeatureFlags requiredFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if (isDepth()) {
            imageUsage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
            requiredFeatures |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
        } else if (_supportsColorAttachment && (!volume || device->supportsVolumeSliceRendering())) {
            imageUsage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            // A render target renders into one depth slice through a 2D view of it.
            if (volume) {
                imageFlags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
            }
        }
        if (_owner->storage()) {
            imageUsage |= VK_IMAGE_USAGE_STORAGE_BIT;
            requiredFeatures |= VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
        }
        if (!vulkanFormatSupportsImage(device->physicalDevice(), _format,
                imageType, VK_IMAGE_TILING_OPTIMAL, imageUsage,
                imageFlags, requiredFeatures, {width, height, depth},
                _mipLevels, _arrayLayers, vulkanSampleCountFlag(static_cast<int>(_owner->samples())))) {
            spdlog::error(
                "VulkanTexture: format {} does not support requested usage {:#x}{}",
                static_cast<int>(_format), static_cast<uint32_t>(imageUsage),
                isCubemap ? " as a cubemap" : (volume ? " as a volume" : ""));
            return false;
        }

        VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imageInfo.imageType = imageType;
        imageInfo.format = _format;
        imageInfo.extent = {width, height, depth};
        imageInfo.mipLevels = _mipLevels;
        imageInfo.arrayLayers = _arrayLayers;
        // A multisampled texture: rendered into and read per sample.
        imageInfo.samples = vulkanSampleCountFlag(static_cast<int>(_owner->samples()));
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = imageUsage;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        imageInfo.flags = imageFlags;

        VmaAllocationCreateInfo allocInfo{};
        allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

        if (vmaCreateImage(_allocator, &imageInfo, &allocInfo, &_image, &_allocation, nullptr) != VK_SUCCESS) {
            spdlog::error("VulkanTexture: failed to create VkImage ({}x{}x{}, fmt={})",
                width, height, depth, static_cast<int>(_format));
            return false;
        }

        _subresourceLayouts.assign(
            static_cast<size_t>(_mipLevels) * _arrayLayers,
            VK_IMAGE_LAYOUT_UNDEFINED);
        return true;
    }

    bool VulkanTexture::createImageView()
    {
        // The whole image, for sampling; render targets make their own attachment views.
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = _image;
        // An array view for several layers, and for a one-layer array (the shader declares one).
        viewInfo.viewType = _owner->isCubemap()
            ? VK_IMAGE_VIEW_TYPE_CUBE
            : _owner->isVolume() ? VK_IMAGE_VIEW_TYPE_3D
            : (_arrayLayers > 1 || _owner->isArray() ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                                     : VK_IMAGE_VIEW_TYPE_2D);
        viewInfo.format = _format;
        // A sampled view may name ONE aspect: a depth-stencil texture samples its depth.
        // Render targets carve their own both-aspect view to attach it.
        viewInfo.subresourceRange.aspectMask =
            (_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? VkImageAspectFlags{VK_IMAGE_ASPECT_DEPTH_BIT} : _aspect;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = _mipLevels;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = _arrayLayers;
        if (vkCreateImageView(_vkDevice, &viewInfo, nullptr, &_imageView) != VK_SUCCESS) {
            spdlog::error("VulkanTexture: failed to create image view");
            _imageView = VK_NULL_HANDLE;
            releaseImageResources();
            return false;
        }
        return true;
    }

    VkImageView VulkanTexture::levelView(const uint32_t level)
    {
        if (_image == VK_NULL_HANDLE || level >= _mipLevels) {
            return VK_NULL_HANDLE;
        }
        if (_levelViews.size() < _mipLevels) {
            _levelViews.resize(_mipLevels, VK_NULL_HANDLE);
        }
        if (_levelViews[level] == VK_NULL_HANDLE) {
            VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            viewInfo.image = _image;
            viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            viewInfo.format = _format;
            viewInfo.subresourceRange.aspectMask = _aspect;
            viewInfo.subresourceRange.baseMipLevel = level;
            viewInfo.subresourceRange.levelCount = 1;
            viewInfo.subresourceRange.baseArrayLayer = 0;
            viewInfo.subresourceRange.layerCount = 1;
            if (vkCreateImageView(_vkDevice, &viewInfo, nullptr, &_levelViews[level]) != VK_SUCCESS) {
                spdlog::error("VulkanTexture: failed to create the view of level {}", level);
                _levelViews[level] = VK_NULL_HANDLE;
            }
        }
        return _levelViews[level];
    }

    void VulkanTexture::releaseImageResources()
    {
        // For a failed upload: nothing has been recorded against these yet, so they
        // are destroyed at once rather than deferred.
        destroySampler();
        if (_imageView != VK_NULL_HANDLE) {
            vkDestroyImageView(_vkDevice, _imageView, nullptr);
            _imageView = VK_NULL_HANDLE;
        }
        for (VkImageView levelView : _levelViews) {
            if (levelView != VK_NULL_HANDLE) vkDestroyImageView(_vkDevice, levelView, nullptr);
        }
        _levelViews.clear();
        if (_image != VK_NULL_HANDLE) {
            if (!_externalImage) {
                vmaDestroyImage(_allocator, _image, _allocation);
            }
            _image = VK_NULL_HANDLE;
            _allocation = VK_NULL_HANDLE;
            _externalImage = false;
        }
        _subresourceLayouts.clear();
    }

    bool VulkanTexture::adoptExternalImage(VulkanGraphicsDevice* device, const VkImage image,
        const VkFormat viewFormat, const VkImageLayout layout)
    {
        if (!device || image == VK_NULL_HANDLE) {
            return false;
        }
        _deviceRef = device;
        _deviceAlive = device->aliveToken();
        _vkDevice = device->device();
        _allocator = device->vmaAllocator();
        retireImage();

        _image = image;
        _allocation = VK_NULL_HANDLE;
        _externalImage = true;
        _format = viewFormat;
        _aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        _arrayLayers = 1;
        _mipLevels = 1;
        _supportsLinearBlit = false;
        _supportsLinearSampling = true;
        _supportsColorAttachment = true;
        _subresourceLayouts.assign(1, layout);
        // A failed view or sampler lets go of the image without destroying it.
        if (!createImageView() || !createSampler(device, _sampler)) {
            releaseImageResources();
            return false;
        }
        // An upload of the owner later finds its own shape here and leaves the image alone.
        _imageShape = currentShape();
        _owner->noteGpuObjectChanged();
        return true;
    }

    void VulkanTexture::noteExternalLayout(const VkImageLayout layout)
    {
        std::fill(_subresourceLayouts.begin(), _subresourceLayouts.end(), layout);
    }

    VkImageLayout VulkanTexture::layout(
        const uint32_t mipLevel, const uint32_t arrayLayer) const
    {
        if (mipLevel >= _mipLevels || arrayLayer >= _arrayLayers ||
            _subresourceLayouts.empty()) {
            return VK_IMAGE_LAYOUT_UNDEFINED;
        }
        return _subresourceLayouts[
            static_cast<size_t>(arrayLayer) * _mipLevels + mipLevel];
    }

    void VulkanTexture::transitionLayout(VkCommandBuffer commandBuffer,
        const VkImageLayout newLayout, const uint32_t baseMipLevel,
        uint32_t levelCount, const uint32_t baseArrayLayer,
        uint32_t layerCount)
    {
        if (_image == VK_NULL_HANDLE || baseMipLevel >= _mipLevels ||
            baseArrayLayer >= _arrayLayers) {
            return;
        }
        if (levelCount == VK_REMAINING_MIP_LEVELS) {
            levelCount = _mipLevels - baseMipLevel;
        }
        if (layerCount == VK_REMAINING_ARRAY_LAYERS) {
            layerCount = _arrayLayers - baseArrayLayer;
        }
        levelCount = std::min(levelCount, _mipLevels - baseMipLevel);
        layerCount = std::min(layerCount, _arrayLayers - baseArrayLayer);

        // Layouts may differ between faces and mips, so barriers are emitted
        // only for the exact subresources that need changing.
        for (uint32_t layer = baseArrayLayer;
             layer < baseArrayLayer + layerCount; ++layer) {
            for (uint32_t mip = baseMipLevel;
                 mip < baseMipLevel + levelCount; ++mip) {
                auto& oldLayout = _subresourceLayouts[
                    static_cast<size_t>(layer) * _mipLevels + mip];
                if (oldLayout == newLayout) {
                    continue;
                }
                // A volume names every depth slice (see UploadTarget::barrierLayers).
                vulkanTransitionImageLayout(commandBuffer, _image,
                    oldLayout, newLayout, _aspect, mip, 1, layer, isVolume() ? VK_REMAINING_ARRAY_LAYERS : 1u);
                oldLayout = newLayout;
            }
        }
    }

    bool VulkanTexture::generateMipmaps(VkCommandBuffer commandBuffer,
        const uint32_t baseArrayLayer, uint32_t layerCount)
    {
        if (!_supportsLinearBlit || _mipLevels <= 1 ||
            baseArrayLayer >= _arrayLayers) {
            return false;
        }
        if (layerCount == VK_REMAINING_ARRAY_LAYERS) {
            layerCount = _arrayLayers - baseArrayLayer;
        }
        layerCount = std::min(layerCount, _arrayLayers - baseArrayLayer);

        transitionLayout(commandBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, _mipLevels - 1, baseArrayLayer, layerCount);

        int32_t mipWidth = static_cast<int32_t>(_owner->width());
        int32_t mipHeight = static_cast<int32_t>(_owner->height());
        // A volume's chain halves its depth too, filtering neighbouring slices together.
        int32_t mipDepth = static_cast<int32_t>(_owner->levelDepth(0));
        for (uint32_t mip = 1; mip < _mipLevels; ++mip) {
            transitionLayout(commandBuffer, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                mip - 1, 1, baseArrayLayer, layerCount);

            const int32_t nextWidth = std::max(mipWidth / 2, 1);
            const int32_t nextHeight = std::max(mipHeight / 2, 1);
            const int32_t nextDepth = std::max(mipDepth / 2, 1);
            const VkImageBlit blit = mipLevelBlit(_aspect, mip, baseArrayLayer, layerCount, mipWidth, mipHeight,
                mipDepth, nextWidth, nextHeight, nextDepth,
                isVolume() && _deviceRef && _deviceRef->volumeBlitSourceZByDestinationDepth());
            vkCmdBlitImage(commandBuffer,
                _image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                _image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                1, &blit, VK_FILTER_LINEAR);
            mipWidth = nextWidth;
            mipHeight = nextHeight;
            mipDepth = nextDepth;
        }

        transitionLayout(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            0, _mipLevels, baseArrayLayer, layerCount);
        return true;
    }

    void VulkanTexture::propertyChanged(uint32_t flag)
    {
        (void)flag;
        // A new sampler handle: a cached descriptor set must be written again.
        if (_vkDevice == VK_NULL_HANDLE || _owner == nullptr) {
            return;
        }
        auto* dev = dynamic_cast<VulkanGraphicsDevice*>(_owner->device());
        if (!dev) return;
        VkSampler replacement = VK_NULL_HANDLE;
        if (!createSampler(dev, replacement)) {
            return;
        }

        // Deferred: descriptors in flight may still reference the old sampler.
        const VkSampler oldSampler = _sampler;
        _sampler = replacement;
        if (oldSampler != VK_NULL_HANDLE) {
            dev->deferDestroy([vkDevice = _vkDevice, sampler = oldSampler] {
                vkDestroySampler(vkDevice, sampler, nullptr);
            });
        }
    }

    bool VulkanTexture::createSampler(
        VulkanGraphicsDevice* device, VkSampler& sampler) const
    {
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        // The same mapping Metal's sampler cache uses, so both backends filter alike.
        const TextureSamplerState state = textureSamplerState(*_owner, device->maxAnisotropy());
        const auto toVkFilter = [](const TextureSamplerState::Filter filter) {
            return filter == TextureSamplerState::Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        };
        samplerInfo.magFilter = _supportsLinearSampling
            ? toVkFilter(state.magFilter) : VK_FILTER_NEAREST;
        samplerInfo.minFilter = _supportsLinearSampling
            ? toVkFilter(state.minFilter) : VK_FILTER_NEAREST;
        // A format that cannot be filtered (an integer one) takes nearest mips and no
        // anisotropy as well: a linear mip mode on it is invalid even with one level.
        samplerInfo.mipmapMode = _supportsLinearSampling && state.mipFilter != TextureSamplerState::Filter::Nearest
            ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = vulkanMapAddressMode(state.addressU);
        samplerInfo.addressModeV = vulkanMapAddressMode(state.addressV);
        samplerInfo.addressModeW = vulkanMapAddressMode(state.addressW);
        samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
        samplerInfo.anisotropyEnable = _supportsLinearSampling && state.maxAnisotropy > 1.0f ? VK_TRUE : VK_FALSE;
        samplerInfo.maxAnisotropy = state.maxAnisotropy;

        const VkResult result =
            vkCreateSampler(device->device(), &samplerInfo, nullptr, &sampler);
        if (result != VK_SUCCESS) {
            sampler = VK_NULL_HANDLE;
            spdlog::error(
                "VulkanTexture: failed to create sampler ({})",
                static_cast<int>(result));
            return false;
        }
        return true;
    }

    bool VulkanTexture::read(GraphicsDevice* device, const TextureReadRegion& region,
        uint8_t* out, const size_t outSize)
    {
        auto* vulkanDevice = dynamic_cast<VulkanGraphicsDevice*>(device);
        if (!vulkanDevice || _image == VK_NULL_HANDLE || !out) {
            return false;
        }
        if (vulkanDevice->recording()) {
            // A one-shot read would run ahead of the unsubmitted work that draws these pixels.
            spdlog::error("VulkanTexture::read: cannot read back while a frame or an "
                "offline scope is recording — close it first");
            return false;
        }
        const uint32_t bytesPerPixel = pixelFormatBytesPerPixel(_owner->format());
        const VkDeviceSize size =
            static_cast<VkDeviceSize>(region.width) * region.height * region.depth * bytesPerPixel;
        if (bytesPerPixel == 0 || outSize < size) {
            return false;
        }

        VkBuffer staging = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        VmaAllocationInfo mapped{};
        if (!vulkanCreateReadbackBuffer(vulkanDevice->vmaAllocator(), size, staging, allocation, &mapped)) {
            spdlog::error("VulkanTexture::read: failed to allocate a {}-byte staging buffer",
                static_cast<size_t>(size));
            return false;
        }

        // The copy hands the subresource back in the layout it was found in.
        const bool submitted = vulkanDevice->runOneShotCommands(
            [&](VkCommandBuffer cmd) { recordCopyToBuffer(cmd, region, staging); });

        bool ok = false;
        if (submitted && mapped.pMappedData) {
            vmaInvalidateAllocation(vulkanDevice->vmaAllocator(), allocation, 0,
                VK_WHOLE_SIZE);
            std::memcpy(out, mapped.pMappedData, static_cast<size_t>(size));
            ok = true;
        } else if (submitted) {
            spdlog::error("VulkanTexture::read: staging buffer is not mapped");
        }
        vmaDestroyBuffer(vulkanDevice->vmaAllocator(), staging, allocation);
        return ok;
    }

    bool VulkanTexture::readAsync(GraphicsDevice* device, const TextureReadRegion& region,
        TextureReadCallback callback)
    {
        auto* vulkanDevice = dynamic_cast<VulkanGraphicsDevice*>(device);
        if (!vulkanDevice || _image == VK_NULL_HANDLE || pixelFormatBytesPerPixel(_owner->format()) == 0) {
            return false;
        }
        vulkanDevice->queueReadback(this, region, std::move(callback));
        return true;
    }

    bool VulkanTexture::isVolume() const
    {
        return _owner && _owner->isVolume();
    }

    PixelFormat VulkanTexture::ownerFormat() const
    {
        return _owner->format();
    }

    void VulkanTexture::recordCopyToBuffer(VkCommandBuffer cmd, const TextureReadRegion& region, VkBuffer buffer)
    {
        // Handed back in the layout it was found in, which its descriptors expect. A volume's
        // slices are its z range.
        const bool volume = isVolume();
        const uint32_t layer = volume ? 0u : region.face;
        const VkImageLayout previous = layout(region.mipLevel, layer);
        transitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, region.mipLevel, 1, layer, 1);

        VkBufferImageCopy copy{};
        // Tightly packed, as the buffer is sized.
        copy.bufferRowLength = 0;
        copy.bufferImageHeight = 0;
        copy.imageSubresource.aspectMask = _aspect;
        copy.imageSubresource.mipLevel = region.mipLevel;
        copy.imageSubresource.baseArrayLayer = layer;
        copy.imageSubresource.layerCount = 1;
        copy.imageOffset = {static_cast<int32_t>(region.x), static_cast<int32_t>(region.y),
            volume ? static_cast<int32_t>(region.face) : 0};
        copy.imageExtent = {region.width, region.height, volume ? region.depth : 1u};
        vkCmdCopyImageToBuffer(cmd, _image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
        vulkanRecordCopyToHostBarrier(cmd);

        if (previous != VK_IMAGE_LAYOUT_UNDEFINED && previous != VK_IMAGE_LAYOUT_PREINITIALIZED) {
            transitionLayout(cmd, previous, region.mipLevel, 1, layer, 1);
        }
    }

    bool VulkanTexture::copyFrom(GraphicsDevice* device, HardwareTexture& source,
        const TextureCopyRegion& region)
    {
        auto* vulkanDevice = dynamic_cast<VulkanGraphicsDevice*>(device);
        auto* vulkanSource = dynamic_cast<VulkanTexture*>(&source);
        if (!vulkanDevice || !vulkanSource || vulkanSource->_image == VK_NULL_HANDLE ||
            _image == VK_NULL_HANDLE) {
            return false;
        }
        if (vulkanDevice->recording()) {
            // A one-shot copy would run ahead of the commands still being recorded.
            spdlog::error("VulkanTexture::copyFrom: cannot copy while a frame or an offline "
                "scope is recording — close it first");
            return false;
        }

        // Both handed back in the layout they were found in; a destination never written is
        // left ready to sample. A volume's slices are its z range.
        const bool volume = isVolume();
        const uint32_t layer = volume ? 0u : region.face;
        const int32_t z = volume ? static_cast<int32_t>(region.face) : 0;
        const VkImageLayout sourcePrevious = vulkanSource->layout(region.sourceMipLevel, layer);
        const VkImageLayout destPrevious = layout(region.destMipLevel, layer);
        const auto restored = [](const VkImageLayout previous) {
            return previous == VK_IMAGE_LAYOUT_UNDEFINED || previous == VK_IMAGE_LAYOUT_PREINITIALIZED
                ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : previous;
        };
        return vulkanDevice->runOneShotCommands([&](VkCommandBuffer cmd) {
            vulkanSource->transitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                region.sourceMipLevel, 1, layer, 1);
            transitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, region.destMipLevel, 1, layer, 1);

            VkImageCopy copy{};
            copy.srcSubresource.aspectMask = vulkanSource->_aspect;
            copy.srcSubresource.mipLevel = region.sourceMipLevel;
            copy.srcSubresource.baseArrayLayer = layer;
            copy.srcSubresource.layerCount = 1;
            copy.srcOffset = {static_cast<int32_t>(region.sourceX), static_cast<int32_t>(region.sourceY), z};
            copy.dstSubresource.aspectMask = _aspect;
            copy.dstSubresource.mipLevel = region.destMipLevel;
            copy.dstSubresource.baseArrayLayer = layer;
            copy.dstSubresource.layerCount = 1;
            copy.dstOffset = {static_cast<int32_t>(region.destX), static_cast<int32_t>(region.destY), z};
            copy.extent = {region.width, region.height, volume ? region.depth : 1u};
            vkCmdCopyImage(cmd, vulkanSource->_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, _image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

            vulkanSource->transitionLayout(cmd, restored(sourcePrevious), region.sourceMipLevel, 1,
                layer, 1);
            transitionLayout(cmd, restored(destPrevious), region.destMipLevel, 1, layer, 1);
        });
    }

    bool VulkanTexture::write(GraphicsDevice* device, const std::span<const TextureWriteRegion> regions,
        const size_t bytesPerPixel)
    {
        auto* vulkanDevice = dynamic_cast<VulkanGraphicsDevice*>(device);
        if (!vulkanDevice || isDepth()) {
            return false;
        }
        if (_image == VK_NULL_HANDLE) {
            uploadImmediate(device);
        }
        if (_image == VK_NULL_HANDLE || !std::all_of(_subresourceLayouts.begin(), _subresourceLayouts.end(),
                [](const VkImageLayout l) { return l == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; })) {
            spdlog::warn("VulkanTexture::write: the image is missing or in use for something else than sampling");
            return false;
        }
        HostUploads host;
        for (const auto& r : regions) {
            const size_t size = static_cast<size_t>(r.width) * r.height * r.depth * bytesPerPixel;
            host.totalSize = alignCopy(host.totalSize) + size;
            host.uploads.push_back({r.data, size, r.mipLevel, r.face, r.width, r.height, r.depth,
                {static_cast<int32_t>(r.x), static_cast<int32_t>(r.y), static_cast<int32_t>(r.z)}});
        }
        auto staged = stageHostUploads(_allocator, _aspect, host);
        if (!staged) {
            return false;
        }
        UploadTarget target{_image, _aspect, _mipLevels, _arrayLayers, _owner->width(), _owner->height(),
            _owner->levelDepth(0), _owner->isVolume()};
        target.reused = target.partial = true;
        vulkanDevice->enqueueUpload(
            [target, stagingBuffer = staged->buffer, regions = std::move(staged->regions)](VkCommandBuffer cmd) {
                recordStagedUpload(cmd, target, stagingBuffer, regions, false);
            },
            [allocator = _allocator, stagingBuffer = staged->buffer, stagingAlloc = staged->allocation] {
                vmaDestroyBuffer(allocator, stagingBuffer, stagingAlloc);
            });
        return true;
    }

    void VulkanTexture::destroySampler()
    {
        if (_sampler != VK_NULL_HANDLE && _vkDevice != VK_NULL_HANDLE) {
            vkDestroySampler(_vkDevice, _sampler, nullptr);
            _sampler = VK_NULL_HANDLE;
        }
    }
}

#endif // VISUTWIN_HAS_VULKAN

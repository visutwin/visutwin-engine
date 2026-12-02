// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Vulkan utility functions: immediate submit, layout transitions, enum mappings.
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <cstddef>
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include "platform/graphics/constants.h"
#include "platform/graphics/stencilParameters.h"
#include "scene/mesh.h"

namespace visutwin::canvas
{
    class VulkanGraphicsDevice;

    /// A mapped host buffer for a readback of `size` bytes; read `mapped`'s pMappedData once
    /// the copy has completed.
    bool vulkanCreateReadbackBuffer(VmaAllocator allocator, VkDeviceSize size, VkBuffer& buffer,
        VmaAllocation& allocation, VmaAllocationInfo* mapped = nullptr);

    /// Makes a copy just recorded into a readback buffer visible to the host.
    void vulkanRecordCopyToHostBarrier(VkCommandBuffer cmd);

    // A layout transition barrier, its stages and access masks derived from the two layouts;
    // an unusual layout falls back to ALL_COMMANDS.
    void vulkanTransitionImageLayout(VkCommandBuffer cmd, VkImage image,
        VkImageLayout oldLayout, VkImageLayout newLayout,
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT,
        uint32_t baseMipLevel = 0, uint32_t levelCount = 1,
        uint32_t baseArrayLayer = 0, uint32_t layerCount = 1);

    // Anything but a power of two in 1..64 is a single sample.
    VkSampleCountFlagBits vulkanSampleCountFlag(int samples);

    class VulkanGraphicsDevice;

    /// Copies `data` into `destination` through the upload queue, fenced on both sides by
    /// `consumerStages` / `consumerAccess`, so submitted frames finish with the old bytes and
    /// later ones see the new. `owner` names the caller in the error log.
    bool vulkanEnqueueBufferUpload(VulkanGraphicsDevice& device, VmaAllocator allocator, VkBuffer destination,
        VkDeviceSize destinationOffset, const void* data, size_t size, VkPipelineStageFlags2 consumerStages,
        VkAccessFlags2 consumerAccess, const char* owner);

    // D24_UNORM_S8_UINT when supported, else D32_SFLOAT_S8_UINT (MoltenVK has no D24S8).
    VkFormat vulkanSupportedDepthStencilFormat(VkPhysicalDevice physicalDevice);
    VkFormat vulkanSupportedDepthFormat(VkPhysicalDevice physicalDevice);

    bool vulkanFormatSupportsImage(VkPhysicalDevice physicalDevice, VkFormat format,
        VkImageType imageType, VkImageTiling tiling, VkImageUsageFlags usage,
        VkImageCreateFlags flags, VkFormatFeatureFlags requiredFeatures,
        VkExtent3D extent = {1, 1, 1}, uint32_t mipLevels = 1,
        uint32_t arrayLayers = 1,
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);

    // The descriptor type of scene-set (set 3) binding `binding`, from shaderBindings.h. The
    // layout and the descriptor writes both use it: a wrong type is undefined behaviour.
    VkDescriptorType vulkanSceneDescriptorType(uint32_t binding);

    // Enum mapping functions.
    VkFormat vulkanMapPixelFormat(PixelFormat format);

    /// Whether a colour format holds integers, and which: an integer attachment clears from
    /// uint32 / int32 values and never blends.
    enum class VulkanIntegerKind { None, Unsigned, Signed };
    VulkanIntegerKind vulkanFormatIntegerKind(VkFormat format);
    VkSamplerAddressMode vulkanMapAddressMode(AddressMode mode);
    VkCullModeFlags vulkanMapCullMode(CullMode mode);
    VkPrimitiveTopology vulkanMapPrimitiveType(PrimitiveType type);
    VkBlendFactor vulkanMapBlendFactor(int factor);
    VkBlendOp vulkanMapBlendOp(int op);

    // The nearest single-source factor for a BLENDMODE_SRC1_* one; others pass through.
    int blendFactorWithoutSrc1(int factor);
    VkCompareOp vulkanMapStencilCompare(StencilCompareFunction function);
    VkStencilOp vulkanMapStencilOperation(StencilOperation operation);
    bool vulkanFormatHasStencil(VkFormat format);

    /// Whether `format` can be a depth-stencil attachment with optimal tiling.
    bool vulkanFormatSupportsDepthAttachment(VkPhysicalDevice physicalDevice, VkFormat format);
}

#endif // VISUTWIN_HAS_VULKAN

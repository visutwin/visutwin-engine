// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Vulkan render target: the attachment views dynamic rendering begins with, and the images
// the target owns (internal depth, multisampled surfaces).
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <vector>
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include "platform/graphics/renderTarget.h"

namespace visutwin::canvas
{
    class VulkanGraphicsDevice;
    namespace gpu { class VulkanTexture; }

    struct VulkanColorAttachment
    {
        // The texture's own view, or one this target carved (ownView).
        VkImageView view = VK_NULL_HANDLE;
        VkFormat    format = VK_FORMAT_UNDEFINED;
        gpu::VulkanTexture* texture = nullptr;  // for layout tracking; may be null
        bool ownView = false;                    // RT created `view` and must destroy it

        // With samples() > 1: rendered into, resolving into `view`.
        VkImage msaaImage = VK_NULL_HANDLE;
        VmaAllocation msaaAllocation = VK_NULL_HANDLE;
        VkImageView msaaView = VK_NULL_HANDLE;
        mutable VkImageLayout msaaLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        // Over multisampled textures `texture` is the samples and this the resolve buffer.
        gpu::VulkanTexture* resolveTexture = nullptr;
        VkImageView resolveView = VK_NULL_HANDLE;
    };

    struct VulkanDepthAttachment
    {
        VkImageView view = VK_NULL_HANDLE;
        VkFormat    format = VK_FORMAT_UNDEFINED;
        gpu::VulkanTexture* texture = nullptr;   // null when internally owned

        // Owned here when depth was asked for without a depth buffer.
        VkImage internalImage = VK_NULL_HANDLE;
        VmaAllocation internalAllocation = VK_NULL_HANDLE;
        mutable VkImageLayout currentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        bool ownView = false;

        // Multisampled depth over a texture-backed depth buffer only.
        VkImage msaaImage = VK_NULL_HANDLE;
        VmaAllocation msaaAllocation = VK_NULL_HANDLE;
        VkImageView msaaView = VK_NULL_HANDLE;
        mutable VkImageLayout msaaLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    };

    class VulkanRenderTarget : public RenderTarget
    {
    public:
        explicit VulkanRenderTarget(const RenderTargetOptions& options);
        ~VulkanRenderTarget() override;

        const std::vector<VulkanColorAttachment>& colorAttachments() const { return _colorAttachments; }
        const VulkanDepthAttachment& depthAttachment() const { return _depthAttachment; }

        bool hasDepthAttachment() const { return _depthAttachment.view != VK_NULL_HANDLE; }

        VkExtent2D extent() const { return {static_cast<uint32_t>(width()),
                                            static_cast<uint32_t>(height())}; }

        // Agrees with samples(), which drops to 1 when the surfaces could not be created.
        VkSampleCountFlagBits sampleCountFlag() const;

    protected:
        void destroyFrameBuffers() override;
        void createFrameBuffers() override;

    private:
        VulkanGraphicsDevice* vulkanDevice() const;

        // False when the format cannot render at that count: the target drops to one sample.
        bool createMultisampledSurfaces(VkFormat internalDepthFormat);

        std::vector<VulkanColorAttachment> _colorAttachments;
        VulkanDepthAttachment _depthAttachment{};
    };
}

#endif // VISUTWIN_HAS_VULKAN

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 27.07.2026
//

#ifdef VISUTWIN_HAS_VULKAN

#include "scene/lighting/worldClusters.h"
#include "vulkanGraphicsDevice.h"
#include "scene/materials/materialMapLanes.h"

#include "platform/graphics/lightingBlock.h"
#include "platform/graphics/lightingDerivation.h"

#include <algorithm>
#include <cstring>
#include <VkBootstrap.h>
#include <SDL3/SDL_vulkan.h>

#include "vulkanIndexBuffer.h"
#include "vulkanRenderPipeline.h"
#include "vulkanRenderTarget.h"
#include "vulkanShader.h"
#include "vulkanShaderCompiler.h"
#include "vulkanTexture.h"
#include "vulkanUniformRingBuffer.h"
#include "vulkanUtils.h"
#include "vulkanVertexBuffer.h"

#include "core/math/color.h"
#include "core/math/vector3.h"
#include "platform/graphics/compute.h"
#include "platform/graphics/renderPass.h"
#include "platform/graphics/shaderFeatures.h"
#include "platform/graphics/texture.h"
#include "scene/materials/material.h"
#include "spdlog/spdlog.h"


namespace visutwin::canvas
{

    namespace
    {
        /// A colour attachment that stores, and clears or loads as the pass's ops say. An integer
        /// format's clear colour is its raw values (uint32 or int32).
        VkRenderingAttachmentInfo colorAttachmentInfo(VkImageView view, const ColorAttachmentOps* colorOps,
            const VkFormat format = VK_FORMAT_UNDEFINED)
        {
            VkRenderingAttachmentInfo info{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            info.imageView = view;
            info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            if (colorOps && colorOps->clear) {
                info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                const Color& c = colorOps->clearValue;
                switch (vulkanFormatIntegerKind(format)) {
                case VulkanIntegerKind::Unsigned:
                    info.clearValue.color.uint32[0] = static_cast<uint32_t>(c.r);
                    info.clearValue.color.uint32[1] = static_cast<uint32_t>(c.g);
                    info.clearValue.color.uint32[2] = static_cast<uint32_t>(c.b);
                    info.clearValue.color.uint32[3] = static_cast<uint32_t>(c.a);
                    break;
                case VulkanIntegerKind::Signed:
                    info.clearValue.color.int32[0] = static_cast<int32_t>(c.r);
                    info.clearValue.color.int32[1] = static_cast<int32_t>(c.g);
                    info.clearValue.color.int32[2] = static_cast<int32_t>(c.b);
                    info.clearValue.color.int32[3] = static_cast<int32_t>(c.a);
                    break;
                case VulkanIntegerKind::None:
                    info.clearValue.color = {{c.r, c.g, c.b, c.a}};
                    break;
                }
            } else {
                info.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            }
            return info;
        }

        // Transitions one offscreen colour attachment into COLOR_ATTACHMENT_OPTIMAL and describes it
        // for the pass.
        VkRenderingAttachmentInfo prepareOffscreenColorAttachment(VkCommandBuffer cmd,
            const VulkanRenderTarget& target, const VulkanColorAttachment& att, const ColorAttachmentOps* colorOps)
        {
            const uint32_t mip = static_cast<uint32_t>(target.mipLevel());
            const uint32_t layer = att.texture->arrayLayers() > 1 ? static_cast<uint32_t>(target.face()) : 0u;
            if (att.texture->layout(mip, layer) != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
                att.texture->transitionLayout(cmd, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, mip, 1, layer, 1);
            }

            // MSAA: draws go to the multisampled surface, resolving into `att.view`, which is sampled.
            const bool multisampled = att.msaaView != VK_NULL_HANDLE;
            if (multisampled) {
                // Never sampled, so it stays in attachment layout; the same-layout barrier still orders
                // this pass's writes after the previous pass's.
                vulkanTransitionImageLayout(cmd, att.msaaImage,
                    att.msaaLayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                att.msaaLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }

            VkRenderingAttachmentInfo info = colorAttachmentInfo(multisampled ? att.msaaView : att.view, colorOps, att.format);
            if (multisampled && target.autoResolve() && colorOps && colorOps->resolve) {
                info.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
                info.resolveImageView = att.view;
                info.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            // A multisampled TEXTURE resolving into the target's resolve buffer.
            if (att.resolveTexture && att.resolveView != VK_NULL_HANDLE && target.autoResolve() && colorOps &&
                colorOps->resolve) {
                if (att.resolveTexture->layout(0, 0) != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
                    att.resolveTexture->transitionLayout(cmd, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, 1, 0, 1);
                }
                info.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
                info.resolveImageView = att.resolveView;
                info.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            return info;
        }
    }

    void VulkanGraphicsDevice::startRenderPass(RenderPass* renderPass)
    {
        if (!recording()) {
            return; // frame skipped at acquire — no command buffer is recording
        }

        VkCommandBuffer cmd = currentCommandBuffer();
        auto* offscreen = renderPass
            ? dynamic_cast<VulkanRenderTarget*>(renderPass->renderTarget().get())
            : nullptr;

        PassAttachments attachments;
        if (offscreen) {
            prepareOffscreenColorAttachments(cmd, *offscreen, renderPass, attachments);
            prepareOffscreenDepthAttachment(cmd, *offscreen, renderPass, attachments);
            attachments.samples = offscreen->sampleCountFlag();
        } else {
            prepareSwapchainAttachments(cmd, renderPass, attachments);
        }

        VkRenderingInfo renderingInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
        renderingInfo.renderArea = {{0, 0}, attachments.extent};
        renderingInfo.layerCount = 1;
        renderingInfo.colorAttachmentCount = static_cast<uint32_t>(attachments.colors.size());
        renderingInfo.pColorAttachments = attachments.colors.empty() ? nullptr : attachments.colors.data();
        renderingInfo.pDepthAttachment = attachments.hasDepth ? &attachments.depth : nullptr;
        renderingInfo.pStencilAttachment = attachments.hasStencil ? &attachments.stencil : nullptr;

        // The timestamps sit OUTSIDE begin/end rendering, so the span includes the load/store work
        // (unlike Metal's stage-boundary sampling).
        if (_vulkanGpuProfiler) {
            _vulkanGpuProfiler->beginPass(cmd,
                renderPass ? renderPass->name() : std::string("backbuffer"));
        }

        vkCmdBeginRendering(cmd, &renderingInfo);
        beginPassState(offscreen, attachments);
    }

    void VulkanGraphicsDevice::prepareOffscreenColorAttachments(VkCommandBuffer cmd, VulkanRenderTarget& target,
        const RenderPass* renderPass, PassAttachments& out)
    {
        out.extent = target.extent();
        static const std::vector<std::shared_ptr<ColorAttachmentOps>> kNoColorOps;
        const auto& colorArrayOps = renderPass ? renderPass->colorArrayOps() : kNoColorOps;
        const auto& attachments = target.colorAttachments();
        for (size_t colorIndex = 0; colorIndex < attachments.size(); ++colorIndex) {
            const auto& att = attachments[colorIndex];
            if (!att.texture) continue;
            const auto colorOps = colorIndex < colorArrayOps.size() ? colorArrayOps[colorIndex] : nullptr;
            out.colors.push_back(prepareOffscreenColorAttachment(cmd, target, att, colorOps.get()));
        }
    }

    void VulkanGraphicsDevice::prepareOffscreenDepthAttachment(VkCommandBuffer cmd, VulkanRenderTarget& target,
        const RenderPass* renderPass, PassAttachments& out)
    {
        if (!target.hasDepthAttachment()) {
            return;
        }
        const auto dsOps = renderPass ? renderPass->depthStencilOps() : nullptr;
        out.hasDepth = true;
        const auto& da = target.depthAttachment();
        out.hasStencil = vulkanFormatHasStencil(da.format);
        const VkImageAspectFlags depthAspect = VK_IMAGE_ASPECT_DEPTH_BIT |
            (out.hasStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);

        VkImage depthImg = da.texture ? da.texture->image() : da.internalImage;
        const uint32_t depthMip = static_cast<uint32_t>(target.mipLevel());
        const uint32_t depthLayer = da.texture && da.texture->arrayLayers() > 1
            ? static_cast<uint32_t>(target.face()) : 0u;
        const VkImageLayout fromLayout = da.texture
            ? da.texture->layout(depthMip, depthLayer)
            : da.currentLayout;

        // A depthReadOnly() pass samples this depth while it is attached, which Vulkan allows only
        // with a read-only attachment (a combined sampler may never be in DEPTH_STENCIL_ATTACHMENT_OPTIMAL).
        // Texture-backed only: internal depth is never sampled.
        const bool depthReadOnly = renderPass && renderPass->depthReadOnly() && da.texture != nullptr;
        const VkImageLayout depthAttachLayout = depthReadOnly
            ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
            : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        if (depthImg != VK_NULL_HANDLE && fromLayout != depthAttachLayout) {
            // An omni cube's pass attaches one face: barrier that layer, not layer 0, or faces 1-5
            // render in the wrong layout.
            if (da.texture) {
                da.texture->transitionLayout(cmd, depthAttachLayout, depthMip, 1, depthLayer, 1);
            } else {
                vulkanTransitionImageLayout(cmd, depthImg, fromLayout, depthAttachLayout, depthAspect, 0, 1, 0, 1);
                da.currentLayout = depthAttachLayout;
            }
        }

        // As the colour, except the resolve is sample-zero (an averaged depth belongs to no
        // surface), and a pass that samples this depth while attached must not resolve into it.
        const bool depthMsaa = da.msaaView != VK_NULL_HANDLE;
        if (depthMsaa) {
            vulkanTransitionImageLayout(cmd, da.msaaImage,
                da.msaaLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, depthAspect);
            da.msaaLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        }

        auto& depthInfo = out.depth;
        depthInfo.imageView = depthMsaa ? da.msaaView : da.view;
        depthInfo.imageLayout = depthMsaa ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : depthAttachLayout;
        if (depthMsaa && target.autoResolve() && !depthReadOnly &&
            dsOps && dsOps->resolveDepth &&
            _depthResolveMode != VK_RESOLVE_MODE_NONE) {
            depthInfo.resolveMode = _depthResolveMode;
            depthInfo.resolveImageView = da.view;
            depthInfo.resolveImageLayout = depthAttachLayout;
        }
        depthInfo.loadOp = (dsOps && dsOps->clearDepth)
            ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        depthInfo.storeOp = (dsOps && dsOps->storeDepth)
            ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthInfo.clearValue.depthStencil = {dsOps ? dsOps->clearDepthValue : 1.0f, 0};

        if (out.hasStencil) {
            out.stencil = depthInfo;
            out.stencil.loadOp = (dsOps && dsOps->clearStencil)
                ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            out.stencil.storeOp = (dsOps && dsOps->storeStencil)
                ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
            out.stencil.clearValue.depthStencil.stencil =
                static_cast<uint32_t>(dsOps ? dsOps->clearStencilValue : 0);
        }
    }

    void VulkanGraphicsDevice::prepareSwapchainAttachments(VkCommandBuffer cmd, const RenderPass* renderPass,
        PassAttachments& out)
    {
        out.extent = _swapchainExtent;
        const auto colorOps = renderPass && !renderPass->colorArrayOps().empty()
            ? renderPass->colorArrayOps()[0] : nullptr;
        const auto dsOps = renderPass ? renderPass->depthStencilOps() : nullptr;

        if (_swapchainImageLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
            vulkanTransitionImageLayout(cmd, _swapchainImages[_swapchainImageIndex],
                _swapchainImageLayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            _swapchainImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }
        // From the TRACKED layout: UNDEFINED would discard depth a later pass of the frame loads.
        if (_depthImageLayout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
            vulkanTransitionImageLayout(cmd, _depthImage,
                _depthImageLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                depthImageAspect());
            _depthImageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        }

        // The antialiased back buffer draws into the multisampled pair, resolves the colour into
        // the swapchain image, stores the samples only when a later pass loads them, and resolves
        // the depth into _depthImage whenever it stores it, so a depth grab reads what was drawn.
        const bool msaa = _msaaColor.view != VK_NULL_HANDLE;
        if (msaa) {
            out.samples = vulkanSampleCountFlag(samples());
            vulkanTransitionImageLayout(cmd, _msaaColor.image, _msaaColor.layout,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            _msaaColor.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            vulkanTransitionImageLayout(cmd, _msaaDepth.image, _msaaDepth.layout,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, depthImageAspect());
            _msaaDepth.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

            VkRenderingAttachmentInfo color = colorAttachmentInfo(_msaaColor.view, colorOps.get());
            color.storeOp = colorOps && colorOps->store
                ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
            if (!colorOps || colorOps->resolve) {
                color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
                color.resolveImageView = _swapchainImageViews[_swapchainImageIndex];
                color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            out.colors.push_back(color);
        } else {
            out.colors.push_back(colorAttachmentInfo(_swapchainImageViews[_swapchainImageIndex], colorOps.get()));
        }

        // The back buffer's depth is cleared unless the pass asks to keep it.
        const bool storeDepth = dsOps && dsOps->storeDepth;
        out.hasDepth = true;
        out.depth.imageView = msaa ? _msaaDepth.view : _depthImageView;
        out.depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        out.depth.loadOp = (dsOps && !dsOps->clearDepth)
            ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        out.depth.storeOp = storeDepth
            ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        out.depth.clearValue.depthStencil = {dsOps ? dsOps->clearDepthValue : 1.0f, 0};
        if (msaa && storeDepth && _depthResolveMode != VK_RESOLVE_MODE_NONE) {
            // The stencil copies this: both aspects resolve with the one mode (see _depthResolveMode).
            out.depth.resolveMode = _depthResolveMode;
            out.depth.resolveImageView = _depthImageView;
            out.depth.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        }

        // The stencil (UI masks) follows the depth: cleared when either is, kept when either is.
        if (vulkanFormatHasStencil(_depthFormat)) {
            out.hasStencil = true;
            out.stencil = out.depth;
            out.stencil.loadOp = (!dsOps || dsOps->clearStencil || dsOps->clearDepth)
                ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            out.stencil.storeOp = (dsOps && (dsOps->storeStencil || dsOps->storeDepth))
                ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
            out.stencil.clearValue.depthStencil.stencil =
                static_cast<uint32_t>(dsOps ? dsOps->clearStencilValue : 0);
        }
    }

    void VulkanGraphicsDevice::beginPassState(VulkanRenderTarget* offscreen, const PassAttachments& attachments)
    {
        _activeOffscreenTarget = offscreen;
        _activeRasterSamples = attachments.samples;
        _activeExtent = attachments.extent;
        _dynamicRenderingActive = true;
        _insideRenderPass = true;
        _currentPipeline = VK_NULL_HANDLE;
        _pushConstantsDirty = true;
        resetBoundDrawState();

        // A depth-only offscreen pass is a shadow map: it takes the same negative-height viewport,
        // which stores the map in the orientation the shadow matrices assume. This flag only drives
        // the white fallbacks for the shadow maps.
        _depthOnlyPass = offscreen && attachments.colors.empty() && attachments.hasDepth;

        // Every pass starts with a full-target viewport and scissor, as Metal's encoder; camera
        // rects are applied afterwards through setViewport / setScissor.
        const VkExtent2D extent = attachments.extent;
        GraphicsDevice::setViewport(0.0f, 0.0f,
            static_cast<float>(extent.width), static_cast<float>(extent.height));
        GraphicsDevice::setScissor(0, 0,
            static_cast<int>(extent.width), static_cast<int>(extent.height));
        applyViewport();
        applyScissor();
        applyDepthBias();
    }

    void VulkanGraphicsDevice::endRenderPass(RenderPass* renderPass)
    {
        if (!_dynamicRenderingActive) {
            _insideRenderPass = false;
            return;
        }

        VkCommandBuffer cmd = currentCommandBuffer();
        vkCmdEndRendering(cmd);
        _dynamicRenderingActive = false;

        if (_vulkanGpuProfiler) {
            _vulkanGpuProfiler->endPass(cmd);
        }

        // Back to SHADER_READ_ONLY, so a later pass may sample the attachments.
        if (_activeOffscreenTarget) {
            const std::vector<std::shared_ptr<ColorAttachmentOps>> emptyColorOps;
            const auto& colorArrayOps = renderPass
                ? renderPass->colorArrayOps()
                : emptyColorOps;
            const auto& attachments =
                _activeOffscreenTarget->colorAttachments();
            for (size_t colorIndex = 0;
                 colorIndex < attachments.size(); ++colorIndex) {
                const auto& att = attachments[colorIndex];
                if (!att.texture) continue;
                const auto colorOps = colorIndex < colorArrayOps.size()
                    ? colorArrayOps[colorIndex] : nullptr;
                const uint32_t mip =
                    static_cast<uint32_t>(_activeOffscreenTarget->mipLevel());
                const uint32_t layer = att.texture->arrayLayers() > 1
                    ? static_cast<uint32_t>(_activeOffscreenTarget->face()) : 0u;
                att.texture->transitionLayout(cmd,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    mip, 1, layer, 1);
                if (att.resolveTexture) {
                    att.resolveTexture->transitionLayout(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 1, 0, 1);
                }
                if (mip == 0 && colorOps && colorOps->genMipmaps) {
                    // An array texture's pass regenerates its layer's chain, a cubemap's last face
                    // pass all six; a Gaussian chain is left to the generator's pass.
                    const Texture* owner = att.texture->owner();
                    if (owner && owner->gaussianMipmaps()) {
                        // left to the generator
                    } else if (owner && owner->isArray() && !owner->isCubemap()) {
                        att.texture->generateMipmaps(cmd, layer, 1);
                    } else {
                        att.texture->generateMipmaps(cmd);
                    }
                }
            }
            if (_activeOffscreenTarget->hasDepthAttachment()) {
                const auto& da = _activeOffscreenTarget->depthAttachment();
                // Only texture-backed depth may go to SHADER_READ_ONLY: internal depth has no SAMPLED_BIT
                // and stays in attachment layout.
                if (da.texture && da.texture->image() != VK_NULL_HANDLE) {
                    // Per face for a layered (omni cube) depth, as in startRenderPass.
                    const bool depthLayered = da.texture->arrayLayers() > 1;
                    da.texture->transitionLayout(cmd,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        static_cast<uint32_t>(_activeOffscreenTarget->mipLevel()), 1,
                        depthLayered
                            ? static_cast<uint32_t>(_activeOffscreenTarget->face()) : 0u,
                        1u);
                }
            }
            _activeOffscreenTarget = nullptr;
        }

        _insideRenderPass = false;
    }

    void VulkanGraphicsDevice::setViewport(const float x, const float y, const float w, const float h)
    {
        GraphicsDevice::setViewport(x, y, w, h);
        if (_dynamicRenderingActive) {
            applyViewport();
        }
    }

    void VulkanGraphicsDevice::setScissor(const int x, const int y, const int w, const int h)
    {
        GraphicsDevice::setScissor(x, y, w, h);
        if (_dynamicRenderingActive) {
            applyScissor();
        }
    }

    void VulkanGraphicsDevice::setDepthBias(const float depthBias, const float slopeScale, const float clamp)
    {
        _depthBiasConstant = depthBias;
        _depthBiasSlope = slopeScale;
        _depthBiasClamp = clamp;
        if (_dynamicRenderingActive) {
            applyDepthBias();
        }
    }

    void VulkanGraphicsDevice::applyViewport()
    {
        VkCommandBuffer cmd = currentCommandBuffer();

        const float w = vw() > 0.0f ? vw() : static_cast<float>(_activeExtent.width);
        const float h = vh() > 0.0f ? vh() : static_cast<float>(_activeExtent.height);

        // Top-left origin with a negative height, so projections written for Metal work unchanged:
        // NDC +Y is the top row of every target, shadow maps included.
        VkViewport viewport{};
        viewport.x = vx();
        viewport.y = vy() + h;
        viewport.width = w;
        viewport.height = -h;
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        vkCmdSetViewport(cmd, 0, 1, &viewport);
    }

    void VulkanGraphicsDevice::applyScissor()
    {
        VkCommandBuffer cmd = currentCommandBuffer();

        const int64_t requestedWidth = sw() > 0
            ? static_cast<int64_t>(sw())
            : static_cast<int64_t>(_activeExtent.width);
        const int64_t requestedHeight = sh() > 0
            ? static_cast<int64_t>(sh())
            : static_cast<int64_t>(_activeExtent.height);
        const int64_t left = std::clamp<int64_t>(sx(), 0, _activeExtent.width);
        const int64_t top = std::clamp<int64_t>(sy(), 0, _activeExtent.height);
        const int64_t right = std::clamp<int64_t>(
            static_cast<int64_t>(sx()) + requestedWidth, left, _activeExtent.width);
        const int64_t bottom = std::clamp<int64_t>(
            static_cast<int64_t>(sy()) + requestedHeight, top, _activeExtent.height);

        VkRect2D scissor{};
        scissor.offset = {
            static_cast<int32_t>(left),
            static_cast<int32_t>(top)
        };
        scissor.extent = {
            static_cast<uint32_t>(right - left),
            static_cast<uint32_t>(bottom - top)
        };
        vkCmdSetScissor(cmd, 0, 1, &scissor);
    }

    void VulkanGraphicsDevice::applyDepthBias()
    {
        VkCommandBuffer cmd = currentCommandBuffer();
        vkCmdSetDepthBias(cmd, _depthBiasConstant, _depthBiasClamp, _depthBiasSlope);
    }

    VkCommandBuffer VulkanGraphicsDevice::prepareDraw(const Primitive& primitive, const bool first)
    {
        if (!_shader && _dynamicRenderingActive && nullVariantSkipsDraw()) {
            // A variant whose program is still compiling: left out until it is built.
            takePendingDrawResources();
            noteDeferredDraw();
            return VK_NULL_HANDLE;
        }
        if (!_shader || !_dynamicRenderingActive) {
            takePendingDrawResources();
            return VK_NULL_HANDLE;
        }

        VkCommandBuffer cmd = currentCommandBuffer();

        auto vulkanShader = std::dynamic_pointer_cast<VulkanShader>(_shader);
        if (!vulkanShader || vulkanShader->vertexModule() == VK_NULL_HANDLE) {
            takePendingDrawResources();
            return VK_NULL_HANDLE;
        }

        const DrawResources resources = takePendingDrawResources();

        // A draw continuing a sequence whose first draw was skipped would use another pipeline.
        if (first) {
            _skippingDrawSequence = !bindDrawPipeline(cmd, primitive, vulkanShader);
        }
        if (_skippingDrawSequence) {
            return VK_NULL_HANDLE;
        }
        applyStencilReference(cmd);
        flushPushConstants(cmd);
        syncHdrPassFlag();

        // Descriptor sets 0-6; a failed allocation skips the draw.
        if (!bindLightingSet(cmd) ||
            !bindMaterialUniformSet(cmd) ||
            !bindMaterialTextureSet(cmd) ||
            !bindSceneTextureSet(cmd) ||
            !bindGeometrySet(cmd, *vulkanShader, resources) ||
            !bindClusterSet(cmd) ||
            !bindGpuDrivenSet(cmd, resources)) {
            return VK_NULL_HANDLE;
        }
        bindBindlessSet(cmd);
        return cmd;
    }

    void VulkanGraphicsDevice::multiDraw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer,
        const std::span<const MultiDrawCommand> commands)
    {
        if (commands.empty()) {
            return;
        }
        if (_precompilePass) {
            requestDrawPipeline(primitive);
            clearVertexBuffer();
            return;
        }
        // Bound and checked ONCE for the list: every sub-draw shares it.
        VkCommandBuffer cmd = prepareDraw(primitive, true);
        if (cmd == VK_NULL_HANDLE) {
            clearVertexBuffer();
            return;
        }
        bool issued = false;
        if (_multiDrawIndirectEnabled && commands.size() > 1) {
            // ONE draw call over the list: the records are the indexed-indirect command; a non-indexed
            // draw takes the 16-byte record without the base vertex.
            const bool indexed = indexBuffer != nullptr;
            const VkDeviceSize stride = indexed ? sizeof(VkDrawIndexedIndirectCommand) : sizeof(VkDrawIndirectCommand);
            VkBuffer buffer = VK_NULL_HANDLE;
            VkDeviceSize offset = 0;
            uint8_t* mapped = nullptr;
            if ((!indexed || bindDrawIndexBuffer(cmd, indexBuffer)) &&
                allocateMultiDrawArgs(stride * commands.size(), buffer, offset, mapped)) {
                if (indexed) {
                    static_assert(sizeof(VkDrawIndexedIndirectCommand) == sizeof(MultiDrawCommand));
                    std::memcpy(mapped, commands.data(), commands.size_bytes());
                } else {
                    auto* records = reinterpret_cast<VkDrawIndirectCommand*>(mapped);
                    for (size_t i = 0; i < commands.size(); ++i) {
                        records[i] = {static_cast<uint32_t>(commands[i].count),
                            static_cast<uint32_t>(commands[i].instanceCount), static_cast<uint32_t>(commands[i].first),
                            static_cast<uint32_t>(commands[i].firstInstance)};
                    }
                }
                vmaFlushAllocation(_vmaAllocator, _multiDrawArgs[_frameIndex].allocation, offset,
                    stride * commands.size());
                const auto drawCount = static_cast<uint32_t>(commands.size());
                if (indexed) {
                    vkCmdDrawIndexedIndirect(cmd, buffer, offset, drawCount, static_cast<uint32_t>(stride));
                } else {
                    vkCmdDrawIndirect(cmd, buffer, offset, drawCount, static_cast<uint32_t>(stride));
                }
                issued = true;
                ++frameCounters().multiDrawIndirectCalls;
            }
        }
        for (const MultiDrawCommand& command : commands) {
            const Primitive narrowed = narrowedPrimitive(primitive, command);
            if (!issued) {
                issueDraw(cmd, narrowed, indexBuffer, command.instanceCount, -1);
            }
            recordDraw(narrowed, command.instanceCount);
        }
        clearVertexBuffer();
    }

    void VulkanGraphicsDevice::multiDrawIndirect(const Primitive& primitive,
        const std::shared_ptr<IndexBuffer>& indexBuffer, const int firstSlot, const int drawCount)
    {
        const VkBuffer buffer = _indirectDrawBuffer;
        _indirectDrawBuffer = VK_NULL_HANDLE;
        if (drawCount <= 0 || firstSlot < 0 || !indexBuffer || buffer == VK_NULL_HANDLE) {
            clearVertexBuffer();
            return;
        }
        if (_precompilePass) {
            requestDrawPipeline(primitive);
            clearVertexBuffer();
            return;
        }
        VkCommandBuffer cmd = prepareDraw(primitive, true);
        if (cmd == VK_NULL_HANDLE) {
            clearVertexBuffer();
            return;
        }
        if (!bindDrawIndexBuffer(cmd, indexBuffer)) {
            clearVertexBuffer();
            return;
        }
        constexpr VkDeviceSize stride = sizeof(VkDrawIndexedIndirectCommand);
        const VkDeviceSize offset = static_cast<VkDeviceSize>(firstSlot) * stride;
        if (_multiDrawIndirectEnabled) {
            vkCmdDrawIndexedIndirect(cmd, buffer, offset, static_cast<uint32_t>(drawCount), stride);
            ++frameCounters().multiDrawIndirectCalls;
        } else {
            for (int i = 0; i < drawCount; ++i) {
                vkCmdDrawIndexedIndirect(cmd, buffer, offset + static_cast<VkDeviceSize>(i) * stride, 1, stride);
            }
        }
        // The counts are on the GPU: each command is a draw of no known instances.
        for (int i = 0; i < drawCount; ++i) {
            recordDraw(primitive, 0);
        }
        clearVertexBuffer();
    }

    void VulkanGraphicsDevice::draw(const Primitive& primitive,
        const std::shared_ptr<IndexBuffer>& indexBuffer,
        int numInstances, int indirectSlot, bool first, bool last)
    {
        if (_precompilePass) {
            requestDrawPipeline(primitive);
            if (last) {
                clearVertexBuffer();
            }
            return;
        }
        VkCommandBuffer cmd = prepareDraw(primitive, first);
        if (cmd == VK_NULL_HANDLE) {
            if (last) {
                clearVertexBuffer();
            }
            return;
        }
        issueDraw(cmd, primitive, indexBuffer, numInstances, indirectSlot);
        recordDraw(primitive, numInstances);

        // The vertex buffer list is consumed by the draw, but the command buffer's bound state is
        // kept: every caller passes first = last = true.
        if (last) {
            clearVertexBuffer();
        }
    }

    void VulkanGraphicsDevice::resetBoundDrawState()
    {
        _bound = BoundDrawState{};
    }

    void VulkanGraphicsDevice::bindSetIfChanged(VkCommandBuffer cmd, const uint32_t index,
        const VkDescriptorSet set, const uint32_t* dynamicOffset)
    {
        bindSetIfChanged(cmd, index, set, dynamicOffset, dynamicOffset ? 1u : 0u);
    }

    void VulkanGraphicsDevice::bindSetIfChanged(VkCommandBuffer cmd, const uint32_t index,
        const VkDescriptorSet set, const uint32_t* dynamicOffsets, const uint32_t dynamicOffsetCount)
    {
        auto& bound = _bound.sets[index];
        std::array<uint32_t, 2> offsets{};
        for (uint32_t i = 0; i < dynamicOffsetCount && i < offsets.size(); ++i) {
            offsets[i] = dynamicOffsets[i];
        }
        if (bound.set == set && bound.dynamicOffsetCount == dynamicOffsetCount && bound.dynamicOffsets == offsets) {
            return;
        }
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
            _renderPipeline->pipelineLayout(), index, 1, &set,
            dynamicOffsetCount, dynamicOffsetCount ? offsets.data() : nullptr);
        bound.set = set;
        bound.dynamicOffsets = offsets;
        bound.dynamicOffsetCount = dynamicOffsetCount;
    }

    VulkanGraphicsDevice::DrawResources VulkanGraphicsDevice::takePendingDrawResources()
    {
        // One-shot, as on Metal: moved out before any fallible work, so an aborted draw cannot leak
        // them into the next.
        DrawResources resources;
        resources.paletteOffset = _pendingPaletteOffset;
        resources.paletteSize = _pendingPaletteSize;
        resources.morphDeltaBuffer = std::move(_pendingMorphDeltaBuffer);
        resources.morphParamsOffset = _pendingMorphParamsOffset;
        resources.morphParamsSize = _pendingMorphParamsSize;
        _pendingPaletteOffset.reset();
        _pendingPaletteSize = 0;
        _pendingMorphParamsOffset.reset();
        _pendingMorphParamsSize = 0;
        resources.particleBuffer = std::move(_pendingParticleBuffer);
        resources.particleOrderBuffer = std::move(_pendingParticleOrderBuffer);
        resources.particleMeshBuffer = std::move(_pendingParticleMeshBuffer);
        resources.particleParams = _pendingParticleParams;
        resources.particleParamsSize = _pendingParticleParamsSize;
        _pendingParticleParamsSize = 0;
        resources.splatBuffer = std::move(_pendingGSplatBuffer);
        resources.splatOrderBuffer = std::move(_pendingGSplatOrderBuffer);
        resources.splatShBuffer = std::move(_pendingGSplatShBuffer);
        resources.splatParams = _pendingGSplatParams;
        resources.splatParamsSize = _pendingGSplatParamsSize;
        _pendingGSplatParamsSize = 0;
        return resources;
    }

    VulkanGraphicsDevice::DrawPipelineTarget VulkanGraphicsDevice::drawPipelineTarget() const
    {
        DrawPipelineTarget target;
        // The per-instance buffer: an isInstancing() format at an upper slot (slot 5), as on Metal.
        for (size_t i = 1; i < _vertexBuffers.size(); ++i) {
            if (_vertexBuffers[i] && _vertexBuffers[i]->format() &&
                _vertexBuffers[i]->format()->isInstancing()) {
                target.instanceFormat = _vertexBuffers[i]->format();
                break;
            }
        }

        // The pipeline is keyed on the attachment formats, which must match the pass's
        // (VUID-vkCmdDrawIndexed-dynamicRenderingUnusedAttachments-08910). A fixed array: this runs
        // per draw.
        target.colorFormats[0] = _swapchainFormat;
        target.colorFormatCount = 1;
        target.depthFormat = _depthFormat;
        // The raster sample count must match what the pass attached.
        target.samples = _activeRasterSamples;
        if (_activeOffscreenTarget) {
            const auto& colors = _activeOffscreenTarget->colorAttachments();
            target.colorFormatCount = std::min(colors.size(), target.colorFormats.size());
            for (size_t i = 0; i < target.colorFormatCount; ++i) {
                target.colorFormats[i] = colors[i].format;
            }
            target.depthFormat = _activeOffscreenTarget->hasDepthAttachment()
                ? _activeOffscreenTarget->depthAttachment().format
                : VK_FORMAT_UNDEFINED;
            target.samples = _activeOffscreenTarget->sampleCountFlag();
        }
        return target;
    }

    void VulkanGraphicsDevice::requestDrawPipeline(const Primitive& primitive)
    {
        auto shader = std::dynamic_pointer_cast<VulkanShader>(_shader);
        if (!shader || shader->vertexModule() == VK_NULL_HANDLE || !_renderPipeline) {
            return;
        }
        // The same inputs bindDrawPipeline gives get(), so the precompiled pipeline is the one found.
        const DrawPipelineTarget target = drawPipelineTarget();
        VulkanPipelineOwners owners;
        owners.shader = shader;
        if (!_vertexBuffers.empty() && _vertexBuffers[0]) {
            owners.vertexFormat = _vertexBuffers[0]->format();
        }
        owners.instanceFormat = target.instanceFormat;
        _renderPipeline->request(drawPipelineDesc(primitive, shader.get(), target), std::move(owners));
    }

    VulkanPipelineDesc VulkanGraphicsDevice::drawPipelineDesc(const Primitive& primitive, VulkanShader* shader,
        const DrawPipelineTarget& target) const
    {
        VulkanPipelineDesc desc;
        desc.primitiveType = primitive.type;
        if (!_vertexBuffers.empty() && _vertexBuffers[0]) {
            desc.vertexFormat = _vertexBuffers[0]->format().get();
        }
        desc.instanceFormat = target.instanceFormat.get();
        desc.shader = shader;
        desc.blendState = _blendState.get();
        desc.depthState = _depthState.get();
        // The skybox shell's culling under the flipped viewport would cull its visible faces: draw it
        // with no culling and the depth-pinned sky vertex stage. Decided from the shader variant, never
        // from the bound material, which a material-less pass (a shadow) may have inherited.
        desc.isSkybox = shader->features().test(ShaderFeature::Skybox);
        desc.cullMode = desc.isSkybox ? CullMode::CULLFACE_NONE : _cullMode;
        desc.stencilEnabled = _stencilEnabled;
        desc.stencilFront = _stencilFront.get();
        desc.stencilBack = _stencilBack.get();
        desc.colorFormats = std::span<const VkFormat>(target.colorFormats.data(), target.colorFormatCount);
        desc.depthFormat = target.depthFormat;
        desc.samples = target.samples;
        return desc;
    }

    void VulkanGraphicsDevice::onBeginPrecompilePass(RenderPass* renderPass)
    {
        // The attachment state startRenderPass would give the pass, without beginning it.
        _activeOffscreenTarget = renderPass
            ? dynamic_cast<VulkanRenderTarget*>(renderPass->renderTarget().get())
            : nullptr;
        _activeRasterSamples = _activeOffscreenTarget ? _activeOffscreenTarget->sampleCountFlag()
            : (_msaaColor.view != VK_NULL_HANDLE ? vulkanSampleCountFlag(samples()) : VK_SAMPLE_COUNT_1_BIT);
    }

    void VulkanGraphicsDevice::onEndPrecompilePass()
    {
        _activeOffscreenTarget = nullptr;
        _activeRasterSamples = VK_SAMPLE_COUNT_1_BIT;
    }

    int VulkanGraphicsDevice::precompilePendingCount() const
    {
        return _renderPipeline ? _renderPipeline->pendingCount() : 0;
    }

    int VulkanGraphicsDevice::precompilePipelineRequests() const
    {
        return _renderPipeline ? _renderPipeline->requestCount() : 0;
    }

    void VulkanGraphicsDevice::waitPrecompileIdle()
    {
        if (_renderPipeline) {
            _renderPipeline->waitIdle();
        }
    }

    bool VulkanGraphicsDevice::bindDrawPipeline(VkCommandBuffer cmd, const Primitive& primitive,
        const std::shared_ptr<VulkanShader>& shader)
    {
        auto vf = !_vertexBuffers.empty() ? _vertexBuffers[0] : nullptr;
        const DrawPipelineTarget target = drawPipelineTarget();
        // The per-instance buffer drawPipelineTarget() took the format from.
        const VulkanVertexBuffer* instancingVB = nullptr;
        for (size_t i = 1; i < _vertexBuffers.size(); ++i) {
            if (_vertexBuffers[i] && _vertexBuffers[i]->format() &&
                _vertexBuffers[i]->format()->isInstancing()) {
                instancingVB = static_cast<VulkanVertexBuffer*>(_vertexBuffers[i].get());
                break;
            }
        }
        VkPipeline pipeline = VK_NULL_HANDLE;
        if (drawMayDefer()) {
            VulkanPipelineOwners owners;
            owners.shader = shader;
            if (vf) {
                owners.vertexFormat = vf->format();
            }
            owners.instanceFormat = target.instanceFormat;
            pipeline = _renderPipeline->tryGet(drawPipelineDesc(primitive, shader.get(), target), std::move(owners));
            if (pipeline == VK_NULL_HANDLE) {
                noteDeferredDraw();
                return false;
            }
        } else {
            pipeline = _renderPipeline->get(drawPipelineDesc(primitive, shader.get(), target));
        }

        if (pipeline == VK_NULL_HANDLE) {
            spdlog::error("VulkanGraphicsDevice: draw skipped because pipeline creation failed");
            return false;
        }
        if (pipeline != _currentPipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            _currentPipeline = pipeline;
            _pushConstantsDirty = true;
        }

        if (vf) {
            auto* vb = static_cast<VulkanVertexBuffer*>(vf.get());
            if (vb->buffer() != VK_NULL_HANDLE && vb->buffer() != _bound.vertexBuffer) {
                VkBuffer buf = vb->buffer();
                VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &buf, &offset);
                _bound.vertexBuffer = buf;
            }
        }

        // At binding 1, the pipeline's per-instance binding.
        if (instancingVB && instancingVB->buffer() != VK_NULL_HANDLE &&
            instancingVB->buffer() != _bound.instanceBuffer) {
            VkBuffer instBuf = instancingVB->buffer();
            VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 1, 1, &instBuf, &offset);
            _bound.instanceBuffer = instBuf;
        }
        return true;
    }

    void VulkanGraphicsDevice::applyStencilReference(VkCommandBuffer cmd)
    {
        // The stencil reference is dynamic in every pipeline, so it is set (0) for a non-stencil
        // draw too: a pass's first draw never depends on earlier state. After that, only on change.
        uint32_t front = 0;
        uint32_t back = 0;
        if (_stencilEnabled && (_stencilFront || _stencilBack)) {
            const auto& effectiveFront = _stencilFront ? _stencilFront : _stencilBack;
            const auto& effectiveBack = _stencilBack ? _stencilBack : _stencilFront;
            front = static_cast<uint32_t>(effectiveFront->reference());
            back = static_cast<uint32_t>(effectiveBack->reference());
        }
        if (_bound.stencilReferenceSet && _bound.stencilReferenceFront == front &&
            _bound.stencilReferenceBack == back) {
            return;
        }
        if (front == back) {
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, front);
        } else {
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_BIT, front);
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_BACK_BIT, back);
        }
        _bound.stencilReferenceSet = true;
        _bound.stencilReferenceFront = front;
        _bound.stencilReferenceBack = back;
    }

    void VulkanGraphicsDevice::flushPushConstants(VkCommandBuffer cmd)
    {
        if (_pushConstantsDirty) {
            vkCmdPushConstants(cmd, _renderPipeline->pipelineLayout(),
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants),
                &_pushConstants);
            _pushConstantsDirty = false;
        }
    }

    void VulkanGraphicsDevice::syncHdrPassFlag()
    {
        // Bit 5: under a camera frame the forward pass outputs linear HDR and compose applies
        // exposure, tone mapping and gamma (AGENTS.md, camera frame).
        const uint32_t hdrBit = 1u << 5;
        const uint32_t flags = hdrPass() ? (_lightingUbo.flagsAndPad[0] | hdrBit)
                                         : (_lightingUbo.flagsAndPad[0] & ~hdrBit);
        if (flags != _lightingUbo.flagsAndPad[0]) {
            _lightingUbo.flagsAndPad[0] = flags;
            _lightingNeedsUpload = true;
        }
        // The contact shadow mask's bindless lane for the pass being drawn.
        if (contactShadowLane() != _lightingUbo.flagsAndPad[2]) {
            _lightingUbo.flagsAndPad[2] = contactShadowLane();
            _lightingNeedsUpload = true;
        }
        if (hiZForwardLane() != _lightingUbo.flagsAndPad[3]) {
            _lightingUbo.flagsAndPad[3] = hiZForwardLane();
            _lightingNeedsUpload = true;
        }
        const AtmosphereLutBinding& atmosphere = atmosphereLutBinding();
        if (std::memcmp(atmosphere.lanes, _lightingUbo.atmosphereLanes, sizeof(atmosphere.lanes)) != 0 ||
            std::memcmp(atmosphere.aerial, _lightingUbo.atmosphereAerial, sizeof(atmosphere.aerial)) != 0) {
            std::memcpy(_lightingUbo.atmosphereLanes, atmosphere.lanes, sizeof(atmosphere.lanes));
            std::memcpy(_lightingUbo.atmosphereAerial, atmosphere.aerial, sizeof(atmosphere.aerial));
            _lightingNeedsUpload = true;
        }
    }

    bool VulkanGraphicsDevice::bindLightingSet(VkCommandBuffer cmd)
    {
        // Set 2: the lighting block, uploaded when it changed; every draw binds the same set at the
        // cached offset.
        if (_lightingNeedsUpload) {
            const auto lightingOffset =
                allocateUniform(&_lightingUbo, sizeof(VulkanLightingUBO));
            if (!lightingOffset) {
                return false;
            }
            _lightingSlotOffset = *lightingOffset;
            _lightingNeedsUpload = false;
        }
        bindSetIfChanged(cmd, 2, _lightingDescriptorSet, &_lightingSlotOffset);
        return true;
    }

    bool VulkanGraphicsDevice::bindMaterialUniformSet(VkCommandBuffer cmd)
    {
        // Set 0: the material block. Statically used by the shader, so it MUST be bound
        // (VUID-vkCmdDrawIndexed-None-08600).
        static const MaterialUniforms defaultMaterialUniforms{};
        const void* uniformData = &defaultMaterialUniforms;
        const Material* reusableMaterial = nullptr;
        const void* overrideKey = nullptr;
        size_t uniformSize = sizeof(MaterialUniforms);
        // A quad pass has no material, so its own uniform block takes this slot.
        if (quadRenderActive() && !quadUniformData().empty()) {
            uniformData = quadUniformData().data();
            uniformSize = quadUniformData().size();
        } else if (_material) {
            size_t customSize = 0;
            const void* customData = _material->customUniformData(customSize);
            if (customData && customSize > 0) {
                uniformData = customData;
                uniformSize = customSize;
            } else if (instanceMaterialUniforms()) {
                // The instance's overrides over the material's block, keyed on itself and its own
                // version.
                uniformData = instanceMaterialUniforms();
                overrideKey = uniformData;
            } else {
                // The material's cached pack, re-packed only after a setter dirtied it.
                uniformData = &_material->packedUniforms();
                reusableMaterial = _material;
            }
        }
        // Every draw of a material whose pack is unchanged this frame shares one ring slot. The
        // version is read AFTER packedUniforms() and is unique across materials. Quad and custom
        // blocks are never reused (nothing versions them). A draw with no material and no quad block
        // uploads the default block once a frame, under a key no material can have.
        static const char kDefaultBlockKey = 0;
        const bool defaultBlock = !_material && uniformData == &defaultMaterialUniforms;
        const void* reuseKey = reusableMaterial ? static_cast<const void*>(reusableMaterial)
            : (defaultBlock ? static_cast<const void*>(&kDefaultBlockKey) : overrideKey);
        const uint64_t reuseVersion = reusableMaterial ? reusableMaterial->uniformsVersion()
            : (overrideKey ? instanceMaterialUniformsVersion() : 0);
        // The draw before this one bound the same block: nothing to look up or bind.
        // The draw's map lanes (materialMapLanes.h) ride binding 1, one ring slot per distinct
        // lanes block this frame.
        const MaterialMapLanes& lanes = drawMapLanes();
        const uint64_t lanesVersion = drawMapLanesVersion();
        std::optional<uint32_t> lanesOffset;
        if (const auto it = _lanesUniformSlots.find(lanesVersion);
            it != _lanesUniformSlots.end() && it->second.frame == _frameSerial) {
            lanesOffset = it->second.offset;
        } else {
            lanesOffset = allocateUniform(&lanes, sizeof(lanes));
            if (lanesOffset) {
                _lanesUniformSlots[lanesVersion] = {*lanesOffset, _frameSerial};
            }
        }
        if (!lanesOffset) {
            return false;
        }
        if (reuseKey && _bound.uniformKey == reuseKey && _bound.uniformVersion == reuseVersion &&
            _bound.sets[0].dynamicOffsetCount == 2 && _bound.sets[0].dynamicOffsets[1] == *lanesOffset) {
            return true;
        }
        std::optional<uint32_t> matOffset;
        const auto reuse = reuseKey ? _materialUniformSlots.find(reuseKey) : _materialUniformSlots.end();
        if (reuse != _materialUniformSlots.end() && reuse->second.frame == _frameSerial &&
            reuse->second.version == reuseVersion) {
            matOffset = reuse->second.offset;
        } else {
            // The descriptor's range is kPerDrawUniformCapacity: the allocation must be that large
            // whatever the payload, or the descriptor reads past what was written.
            std::array<uint8_t, kPerDrawUniformCapacity> perDrawBlock{};
            std::memcpy(perDrawBlock.data(), uniformData,
                std::min(uniformSize, perDrawBlock.size()));
            matOffset = allocateUniform(perDrawBlock.data(), perDrawBlock.size());
            if (matOffset && reuseKey) {
                _materialUniformSlots[reuseKey] = {reuseVersion, *matOffset, _frameSerial};
                ++_materialUniformSlotsWritten;
            }
        }
        if (!matOffset) {
            return false;
        }
        const std::array<uint32_t, 2> set0Offsets{*matOffset, *lanesOffset};
        bindSetIfChanged(cmd, 0, _materialDescriptorSet, set0Offsets.data(), 2);
        // A block with no key (a quad's or a custom one) is never taken for a repeat.
        _bound.uniformKey = reuseKey;
        _bound.uniformVersion = reuseVersion;
        return true;
    }

    bool VulkanGraphicsDevice::bindMaterialTextureSet(VkCommandBuffer cmd)
    {
        // Set 1: the quad inputs (a material's maps come from the bindless table), cached per
        // frame slot by their image and sampler tuples.

        // A draw with quad inputs bound is always rebuilt; so is a pass's first draw.
        bool quadInputs = quadRenderActive();
        for (const Texture* quadTexture : quadTextureBindings()) {
            quadInputs = quadInputs || quadTexture != nullptr;
        }
        const uint64_t materialVersion = _material ? _material->uniformsVersion() : 0;
        if (!quadInputs && _bound.textureSetKnown && _bound.textureMaterial == _material &&
            _bound.textureMaterialVersion == materialVersion) {
            bindSetIfChanged(cmd, 1, _bound.textureSet);
            return true;
        }

        std::array<VkDescriptorImageInfo, kMaterialTextureBindings.size()> imageInfos{};
        writeDefaultMaterialTextureInfos(imageInfos);
        writeQuadTextureInfos(imageInfos);

        const VkDescriptorSet texSet = getOrCreateImageDescriptorSet(
            _renderPipeline->textureSetLayout(), imageInfos);
        if (texSet == VK_NULL_HANDLE) {
            return false;
        }
        bindSetIfChanged(cmd, 1, texSet);
        _bound.textureSetKnown = !quadInputs;
        _bound.textureMaterial = _material;
        _bound.textureMaterialVersion = materialVersion;
        _bound.textureSet = texSet;
        return true;
    }

    void VulkanGraphicsDevice::writeDefaultMaterialTextureInfos(std::span<VkDescriptorImageInfo> imageInfos) const
    {
        // The separate images read through the shared sampler at 24, so each descriptor carries
        // only its image.
        constexpr int kExtraSampler = static_cast<int>(kMaterialExtraSamplerBinding);
        const VkSampler extraSampler = quadRenderActive() ? _quadExtraSampler : _materialExtraSampler;
        for (size_t i = 0; i < imageInfos.size(); ++i) {
            const int slot = kMaterialTextureBindings[i];
            imageInfos[i].sampler = (slot == kExtraSampler) ? extraSampler
                : (vulkanMaterialBindingIsSeparateImage(static_cast<uint32_t>(slot)) ? VK_NULL_HANDLE : _defaultSampler);
            imageInfos[i].imageView =
                (slot == kExtraSampler) ? VK_NULL_HANDLE : _whiteImageView;
            imageInfos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }

    void VulkanGraphicsDevice::writeQuadTextureInfos(std::span<VkDescriptorImageInfo> imageInfos) const
    {
        // Quad slot i is the i-th binding of kMaterialTextureBindings, NOT binding i (AGENTS.md,
        // depth of field): slot 6 is binding 17, a SEPARATE image read through the extra sampler at
        // 24, slot 7 is binding 19. Inputs 8 and up are the separate images VT_QUAD_EXTRA_INPUTS
        // names (shaderBindings::quadInputDescriptorIndex).
        for (size_t input = 0; input < quadTextureBindings().size(); ++input) {
            const size_t slotIndex = shaderBindings::quadInputDescriptorIndex(input);
            if (slotIndex >= imageInfos.size()) {
                continue;
            }
            const int binding = kMaterialTextureBindings[slotIndex];
            Texture* quadTexture = quadTextureBinding(input);
            if (!quadTexture) {
                continue;
            }
            auto* vkTex = static_cast<gpu::VulkanTexture*>(quadTexture->impl());
            if (!vkTex || vkTex->imageView() == VK_NULL_HANDLE) {
                continue;
            }
            imageInfos[slotIndex].imageView = vkTex->imageView();
            if (!vulkanMaterialBindingIsSeparateImage(static_cast<uint32_t>(binding)) &&
                vkTex->sampler() != VK_NULL_HANDLE) {
                imageInfos[slotIndex].sampler = vkTex->sampler();
            }
            if (vkTex->isDepth()) {
                // Point-sample depth: a quad pass reconstructs positions from it, and a bilinear tap across
                // a silhouette is a depth of neither surface. The shadow sampler is nearest, clamp, mip-less.
                imageInfos[slotIndex].sampler = _shadowSampler;
                // Declare the read-only layout the producer left: SHADER_READ_ONLY after endRenderPass,
                // DEPTH_STENCIL_READ_ONLY for a depth grab's copy. The wrong one is a validation error.
                const VkImageLayout tracked = vkTex->layout(0, 0);
                imageInfos[slotIndex].imageLayout =
                    tracked == VK_IMAGE_LAYOUT_UNDEFINED
                        ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                        : tracked;
            }
        }
    }

    VkImageView VulkanGraphicsDevice::sceneTextureView(Texture* texture) const
    {
        // These set-3 slots are sampler2D, so the view must be plain 2D; otherwise white.
        if (texture) {
            auto* vkTex = static_cast<gpu::VulkanTexture*>(texture->impl());
            if (vkTex && vkTex->imageView() != VK_NULL_HANDLE && vkTex->arrayLayers() <= 1) {
                return vkTex->imageView();
            }
        }
        return _whiteImageView;
    }

    VkImageView VulkanGraphicsDevice::sceneCubeView(Texture* texture) const
    {
        // White when unbound: an omni slot then reads fully lit, and a 2D view never backs a
        // samplerCube.
        if (texture) {
            auto* vkTex = static_cast<gpu::VulkanTexture*>(texture->impl());
            if (vkTex && vkTex->imageView() != VK_NULL_HANDLE) {
                return vkTex->imageView();
            }
        }
        return _whiteCubeImageView;
    }

    bool VulkanGraphicsDevice::isActiveColorAttachment(Texture* texture) const
    {
        if (!texture || !_activeOffscreenTarget) {
            return false;
        }
        auto* vkTex = static_cast<gpu::VulkanTexture*>(texture->impl());
        if (!vkTex) {
            return false;
        }
        for (const auto& att : _activeOffscreenTarget->colorAttachments()) {
            if (att.texture == vkTex) {
                return true;
            }
        }
        return false;
    }

    bool VulkanGraphicsDevice::bindSceneTextureSet(VkCommandBuffer cmd)
    {
        // Set 3: scene textures.

        // During a shadow render the shadow map is the attachment being written: bind white.
        bool shadowIsActiveAttachment = false;
        if (_activeOffscreenTarget && !_activeOffscreenTarget->colorAttachments().empty()) {
            const auto* attachment = _activeOffscreenTarget->colorAttachments()[0].texture;
            for (Texture* shadowMap : {_shadowMapTexture, _shadowMapTexture1}) {
                shadowIsActiveAttachment = shadowIsActiveAttachment || (shadowMap &&
                    attachment == static_cast<gpu::VulkanTexture*>(shadowMap->impl()));
            }
        }
        const bool hideShadowMaps = _depthOnlyPass || shadowIsActiveAttachment;

        std::array<VkDescriptorImageInfo, kSceneTextureBindingCount> sceneInfos{};
        // Binding 0: the environment atlas, through the clamp-to-edge env sampler.
        sceneInfos[0].sampler = _envSampler;
        sceneInfos[0].imageView = sceneTextureView(_envAtlasTexture);

        // Bindings 1 and 22: the directional shadow maps, separate images read through the shared
        // samplers at 12 (linear, EVSM) and 13 (nearest, depth).
        sceneInfos[1].imageView = hideShadowMaps
            ? _whiteImageView : sceneTextureView(_shadowMapTexture);
        sceneInfos[22].imageView = hideShadowMaps
            ? _whiteImageView : sceneTextureView(_shadowMapTexture1);
        // A VSM spot's moments are filtered (linear clamp); a depth map is read nearest.
        sceneInfos[2].sampler = _localShadowVsm0 ? _envSampler : _shadowSampler;
        sceneInfos[2].imageView = _depthOnlyPass
            ? _whiteImageView : sceneTextureView(_localShadowTexture0);
        sceneInfos[3].sampler = _localShadowVsm1 ? _envSampler : _shadowSampler;
        sceneInfos[3].imageView = _depthOnlyPass
            ? _whiteImageView : sceneTextureView(_localShadowTexture1);
        sceneInfos[4].sampler = _shadowSampler;
        sceneInfos[4].imageView = _depthOnlyPass
            ? _whiteCubeImageView : sceneCubeView(_omniShadowCube0);
        sceneInfos[5].sampler = _shadowSampler;
        sceneInfos[5].imageView = _depthOnlyPass
            ? _whiteCubeImageView : sceneCubeView(_omniShadowCube1);
        // Bindings 6-11 are separate images, read through the shared samplers at 12-13.
        sceneInfos[6].imageView = sceneCubeView(_skyboxCubeTexture);
        sceneInfos[7].imageView = sceneCubeView(_reflectionProbeTexture);
        sceneInfos[8].imageView = sceneTextureView(_areaLightLut1);
        sceneInfos[9].imageView = sceneTextureView(_areaLightLut2);
        sceneInfos[10].imageView = sceneTextureView(sceneColorMap());
        sceneInfos[11].imageView = sceneTextureView(sceneDepthGrabMap());
        // Binding 14: the clustered shadow atlas, hidden during a depth-only pass, when it is the
        // attachment being written.
        sceneInfos[14].imageView = _depthOnlyPass
            ? _whiteImageView : sceneTextureView(_clusterShadowAtlas);
        // Bindings 15/16: planar reflection colour and distance. White would pass for a bound map, so
        // availability rides reflectionDepthParams.zw. A colour attachment of the ACTIVE pass (the
        // reflection camera's own) is unbound to white rather than skipped: descriptor state persists,
        // and a sampled attachment is a layout mismatch.
        sceneInfos[15].imageView = isActiveColorAttachment(reflectionMap())
            ? _whiteImageView : sceneTextureView(reflectionMap());
        sceneInfos[16].imageView = isActiveColorAttachment(reflectionDepthMap())
            ? _whiteImageView : sceneTextureView(reflectionDepthMap());
        // Bindings 17-20: light cookies; white is the identity mask.
        sceneInfos[17].imageView = sceneTextureView(_cookieTexture2D0);
        sceneInfos[18].imageView = sceneTextureView(_cookieTexture2D1);
        sceneInfos[19].imageView = sceneCubeView(_cookieTextureCube0);
        sceneInfos[20].imageView = sceneCubeView(_cookieTextureCube1);
        // Binding 21: lighting-mode SSAO, white (unoccluded) when none was published; read only
        // under VT_FEATURE_SSAO, set from the same texture.
        sceneInfos[21].imageView = sceneTextureView(ssaoForwardTexture());
        // Binding 23: the clustered cookie atlas, through the linear sampler at 12; white while it
        // is the cookie pass's attachment or absent.
        sceneInfos[23].imageView = isActiveColorAttachment(_clusterCookieAtlas)
            ? _whiteImageView : sceneTextureView(_clusterCookieAtlas);
        // Binding 24: the application's texture for its chunk overrides (UserShaderData).
        sceneInfos[24].imageView = sceneTextureView(_userShaderTexture);
        for (auto& sceneInfo : sceneInfos) {
            sceneInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        // Sampler-only: linear clamp for the LUTs, cubes and colour grab, nearest for the depth.
        sceneInfos[12] = {};
        sceneInfos[12].sampler = _envSampler;
        sceneInfos[13] = {};
        sceneInfos[13].sampler = _shadowSampler;

        const VkDescriptorSet sceneSet = getOrCreateImageDescriptorSet(
            _renderPipeline->sceneSetLayout(), sceneInfos);
        if (sceneSet == VK_NULL_HANDLE) {
            return false;
        }
        bindSetIfChanged(cmd, 3, sceneSet);
        return true;
    }

    bool VulkanGraphicsDevice::bindGeometrySet(VkCommandBuffer cmd, const VulkanShader& shader,
        const DrawResources& resources)
    {
        // Set 4: deformation data, selected by the shader's features.
        const ShaderFeatureSet& shaderFeatures = shader.features();
        // Every motion-vector draw carries a palette: its previous transform.
        const bool usesPalette =
            shaderFeatures.test(ShaderFeature::Skinning) ||
            shaderFeatures.test(ShaderFeature::DynamicBatch) ||
            shaderFeatures.test(ShaderFeature::MotionVectors);
        const bool usesMorph = shaderFeatures.test(ShaderFeature::Morphing);
        if (!usesPalette && !usesMorph) {
            return true;
        }
        if ((usesPalette && (!resources.paletteOffset || resources.paletteSize == 0)) ||
            (usesMorph && (!resources.morphDeltaBuffer || !resources.morphParamsOffset ||
                           resources.morphParamsSize == 0))) {
            spdlog::error(
                "VulkanGraphicsDevice: draw skipped because required "
                "palette/morph geometry state was not supplied");
            return false;
        }

        const VkDescriptorSet geometrySet = allocateFrameDescriptorSet(
            _renderPipeline->geometrySetLayout());
        if (geometrySet == VK_NULL_HANDLE) {
            return false;
        }

        std::array<VkDescriptorBufferInfo, 3> infos{};
        std::array<VkWriteDescriptorSet, 3> writes{};
        uint32_t writeCount = 0;
        auto appendBuffer = [&](const uint32_t binding,
                                const VkDescriptorType type,
                                const VkBuffer buffer,
                                const VkDeviceSize offset,
                                const VkDeviceSize range) {
            infos[writeCount] = {buffer, offset, range};
            auto& write = writes[writeCount];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = geometrySet;
            write.dstBinding = binding;
            write.descriptorType = type;
            write.descriptorCount = 1;
            write.pBufferInfo = &infos[writeCount];
            ++writeCount;
        };
        if (usesPalette) {
            appendBuffer(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                _uniformRing->buffer(), *resources.paletteOffset, resources.paletteSize);
        }
        if (usesMorph) {
            auto* morphBuffer =
                static_cast<VulkanVertexBuffer*>(resources.morphDeltaBuffer.get());
            appendBuffer(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                morphBuffer->buffer(), 0, VK_WHOLE_SIZE);
            appendBuffer(2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                _uniformRing->buffer(), *resources.morphParamsOffset,
                resources.morphParamsSize);
        }
        vkUpdateDescriptorSets(_device, writeCount, writes.data(), 0, nullptr);
        bindSetIfChanged(cmd, 4, geometrySet);
        return true;
    }

    bool VulkanGraphicsDevice::bindClusterSet(VkCommandBuffer cmd)
    {
        // Specialization does not remove declared descriptors, so set 5 must be valid for every
        // forward draw: non-clustered draws bind zero sentinels.
        if (_clusterSentinelFrame != _frameSerial) {
            // Once a frame, not once per draw: the zero blocks never change.
            std::array<uint8_t, sizeof(GpuClusteredLight)> emptyLight{};
            const uint32_t emptyCell = 0;
            _clusterSentinelLightOffset = allocateUniform(emptyLight.data(), emptyLight.size());
            _clusterSentinelCellOffset = allocateUniform(&emptyCell, sizeof(emptyCell));
            _clusterSentinelFrame = _frameSerial;
        }
        const auto lightOffset = _clusterLightOffset ? _clusterLightOffset : _clusterSentinelLightOffset;
        const auto cellOffset = _clusterCellOffset ? _clusterCellOffset : _clusterSentinelCellOffset;
        if (!lightOffset || !cellOffset) return false;
        const VkDeviceSize lightSize = _clusterLightOffset ? _clusterLightSize : sizeof(GpuClusteredLight);
        const VkDeviceSize cellSize = _clusterCellOffset ? _clusterCellSize : sizeof(uint32_t);
        // One set per distinct cluster binding per frame.
        VkDescriptorSet clusterSet = VK_NULL_HANDLE;
        if (_clusterSetReuse.frame == _frameSerial && _clusterSetReuse.lightOffset == *lightOffset &&
            _clusterSetReuse.cellOffset == *cellOffset && _clusterSetReuse.lightSize == lightSize &&
            _clusterSetReuse.cellSize == cellSize) {
            clusterSet = _clusterSetReuse.set;
        } else {
            clusterSet = allocateFrameDescriptorSet(_renderPipeline->clusterSetLayout());
            if (clusterSet == VK_NULL_HANDLE) return false;
            std::array<VkDescriptorBufferInfo, 2> infos{{
                {_uniformRing->buffer(), *lightOffset, lightSize},
                {_uniformRing->buffer(), *cellOffset, cellSize},
            }};
            std::array<VkWriteDescriptorSet, 2> writes{};
            for (uint32_t i = 0; i < writes.size(); ++i) {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = clusterSet;
                writes[i].dstBinding = i;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[i].descriptorCount = 1;
                writes[i].pBufferInfo = &infos[i];
            }
            vkUpdateDescriptorSets(_device, writes.size(), writes.data(), 0, nullptr);
            _clusterSetReuse = {*lightOffset, *cellOffset, lightSize, cellSize, _frameSerial, clusterSet};
        }
        bindSetIfChanged(cmd, 5, clusterSet);
        return true;
    }

    bool VulkanGraphicsDevice::bindGpuDrivenSet(VkCommandBuffer cmd, const DrawResources& resources)
    {
        // Set 6: GPU-driven resources (particles or splats).
        if (!resources.particleBuffer && !resources.splatBuffer) {
            return true;
        }
        const bool particleDraw = resources.particleBuffer != nullptr;
        const void* paramsData = particleDraw
            ? static_cast<const void*>(resources.particleParams.data())
            : static_cast<const void*>(resources.splatParams.data());
        const size_t paramsSize = particleDraw
            ? resources.particleParamsSize : resources.splatParamsSize;
        auto paramsOffset = allocateUniform(paramsData, paramsSize);
        auto primary = std::dynamic_pointer_cast<VulkanVertexBuffer>(
            particleDraw ? resources.particleBuffer : resources.splatBuffer);
        // A particle draw writes bindings 1 and 2 too, since the shader declares them: its draw
        // order and its mesh's vertices, or the pool.
        auto order = std::dynamic_pointer_cast<VulkanVertexBuffer>(particleDraw
            ? (resources.particleOrderBuffer ? resources.particleOrderBuffer : resources.particleBuffer)
            : resources.splatOrderBuffer);
        // Binding 2 is always written: a splat without SH coefficients binds its own buffer
        // there, which the shader does not read with no SH bands.
        auto sh = std::dynamic_pointer_cast<VulkanVertexBuffer>(particleDraw
            ? (resources.particleMeshBuffer ? resources.particleMeshBuffer : resources.particleBuffer)
            : (resources.splatShBuffer ? resources.splatShBuffer : resources.splatBuffer));
        if (!paramsOffset || !primary || !primary->buffer() || !order || !order->buffer()
            || !sh || !sh->buffer()) {
            return false;
        }
        const VkDescriptorSet gpuSet = allocateFrameDescriptorSet(
            _renderPipeline->gpuDrivenSetLayout());
        if (gpuSet == VK_NULL_HANDLE) return false;
        std::array<VkDescriptorBufferInfo, 4> infos{};
        infos[0] = {primary->buffer(), 0, VK_WHOLE_SIZE};
        infos[1] = {order->buffer(), 0, VK_WHOLE_SIZE};
        infos[2] = {sh->buffer(), 0, VK_WHOLE_SIZE};
        infos[3] = {_uniformRing->buffer(), *paramsOffset, paramsSize};
        std::array<VkWriteDescriptorSet, 4> writes{};
        uint32_t writeCount = 0;
        const auto addWrite = [&](uint32_t binding, VkDescriptorType type) {
            auto& write = writes[writeCount++];
            write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = gpuSet;
            write.dstBinding = binding;
            write.descriptorCount = 1;
            write.descriptorType = type;
            write.pBufferInfo = &infos[binding];
        };
        addWrite(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addWrite(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addWrite(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addWrite(3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        vkUpdateDescriptorSets(_device, writeCount, writes.data(), 0, nullptr);
        bindSetIfChanged(cmd, 6, gpuSet);
        return true;
    }

    bool VulkanGraphicsDevice::bindDrawIndexBuffer(VkCommandBuffer cmd, const std::shared_ptr<IndexBuffer>& indexBuffer)
    {
        auto* ib = static_cast<VulkanIndexBuffer*>(indexBuffer.get());
        if (!ib || ib->buffer() == VK_NULL_HANDLE) {
            return false;
        }
        if (ib->buffer() != _bound.indexBuffer || ib->indexType() != _bound.indexType) {
            vkCmdBindIndexBuffer(cmd, ib->buffer(), 0, ib->indexType());
            _bound.indexBuffer = ib->buffer();
            _bound.indexType = ib->indexType();
        }
        return true;
    }

    bool VulkanGraphicsDevice::allocateMultiDrawArgs(const VkDeviceSize bytes, VkBuffer& buffer, VkDeviceSize& offset,
        uint8_t*& mapped)
    {
        // A host-visible buffer per frame slot, rewound at frame start; a frame that asks for more
        // retires it (its draws still read it) and continues in a larger one.
        if (_frames.empty()) {
            return false;
        }
        if (_multiDrawArgs.size() != _frames.size()) {
            destroyMultiDrawArgs();
            _multiDrawArgs.resize(_frames.size());
        }
        MultiDrawArgs& args = _multiDrawArgs[_frameIndex];
        const VkDeviceSize aligned = (args.used + 15) & ~VkDeviceSize{15};
        if (args.buffer == VK_NULL_HANDLE || aligned + bytes > args.capacity) {
            const VkDeviceSize capacity = std::max<VkDeviceSize>({VkDeviceSize{16384}, args.capacity * 2, bytes});
            if (args.buffer != VK_NULL_HANDLE) {
                deferDestroy([allocator = _vmaAllocator, oldBuffer = args.buffer, oldAllocation = args.allocation] {
                    vmaDestroyBuffer(allocator, oldBuffer, oldAllocation);
                });
                args = {};
            }
            VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bufferInfo.size = capacity;
            bufferInfo.usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
            VmaAllocationCreateInfo allocationInfo{};
            allocationInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
            allocationInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
            VmaAllocationInfo mappedInfo{};
            if (vmaCreateBuffer(_vmaAllocator, &bufferInfo, &allocationInfo, &args.buffer, &args.allocation,
                    &mappedInfo) != VK_SUCCESS || !mappedInfo.pMappedData) {
                args = {};
                return false;
            }
            args.mapped = static_cast<uint8_t*>(mappedInfo.pMappedData);
            args.capacity = capacity;
            args.used = 0;
        }
        offset = (args.used + 15) & ~VkDeviceSize{15};
        buffer = args.buffer;
        mapped = args.mapped + offset;
        args.used = offset + bytes;
        return true;
    }

    void VulkanGraphicsDevice::destroyMultiDrawArgs()
    {
        for (MultiDrawArgs& args : _multiDrawArgs) {
            if (args.buffer != VK_NULL_HANDLE) {
                vmaDestroyBuffer(_vmaAllocator, args.buffer, args.allocation);
            }
            args = {};
        }
        _multiDrawArgs.clear();
    }

    void VulkanGraphicsDevice::issueDraw(VkCommandBuffer cmd, const Primitive& primitive,
        const std::shared_ptr<IndexBuffer>& indexBuffer, const int numInstances, const int indirectSlot)
    {
        // An indirect slot applies to this one draw only.
        const bool indirect = indirectSlot >= 0 && _indirectDrawBuffer != VK_NULL_HANDLE;
        if (indexBuffer) {
            if (!bindDrawIndexBuffer(cmd, indexBuffer)) {
                return;
            }
            if (indirect) {
                vkCmdDrawIndexedIndirect(cmd, _indirectDrawBuffer,
                    static_cast<VkDeviceSize>(indirectSlot) * sizeof(VkDrawIndexedIndirectCommand),
                    1, sizeof(VkDrawIndexedIndirectCommand));
                _indirectDrawBuffer = VK_NULL_HANDLE;
            } else {
                vkCmdDrawIndexed(cmd, primitive.count, numInstances,
                    primitive.base, primitive.baseVertex, static_cast<uint32_t>(primitive.firstInstance));
            }
        } else if (indirect) {
            vkCmdDrawIndirect(cmd, _indirectDrawBuffer,
                static_cast<VkDeviceSize>(indirectSlot) * sizeof(VkDrawIndirectCommand),
                1, sizeof(VkDrawIndirectCommand));
            _indirectDrawBuffer = VK_NULL_HANDLE;
        } else {
            vkCmdDraw(cmd, primitive.count, numInstances, primitive.base,
                static_cast<uint32_t>(primitive.firstInstance));
        }
    }

    void VulkanGraphicsDevice::copyRenderTarget(RenderTarget* source,
        Texture* colorDestination, Texture* depthDestination)
    {
        if (!recording() || _dynamicRenderingActive) return;
        if (!colorDestination && !depthDestination) return;

        VkCommandBuffer cmd = currentCommandBuffer();

        // One copy for both grabs; they differ in the aspect, the fallback source and the layout
        // the source returns to.
        const auto copyAspect = [&](Texture* sourceTexture, Texture* destination,
                                    const VkImageAspectFlags aspect,
                                    VkImage fallbackImage, VkImageLayout& fallbackLayout,
                                    const VkImageLayout fallbackRestoreLayout,
                                    const VkImageLayout sourceRestoreLayout) {
            if (!destination) return;
            auto* src = sourceTexture
                ? dynamic_cast<gpu::VulkanTexture*>(sourceTexture->impl()) : nullptr;
            if (!src && fallbackImage == VK_NULL_HANDLE) return;

            destination->upload();
            auto* dst = dynamic_cast<gpu::VulkanTexture*>(destination->impl());
            if (!dst) return;

            const uint32_t width = destination->width();
            const uint32_t height = destination->height();
            VkImage sourceImage = src ? src->image() : fallbackImage;

            // A depth-stencil image is transitioned with BOTH aspects; the copy takes only one.
            const VkImageAspectFlags fallbackBarrierAspect =
                aspect == VK_IMAGE_ASPECT_DEPTH_BIT ? depthImageAspect() : aspect;
            if (src) {
                src->transitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, 1, 0, 1);
            } else {
                vulkanTransitionImageLayout(cmd, sourceImage, fallbackLayout,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, fallbackBarrierAspect);
                fallbackLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            }
            dst->transitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

            VkImageCopy copy{};
            copy.srcSubresource = {aspect, 0, 0, 1};
            copy.dstSubresource = {aspect, 0, 0, 1};
            copy.extent = {width, height, 1};
            vkCmdCopyImage(cmd, sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                dst->image(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

            if (src) {
                src->transitionLayout(cmd, sourceRestoreLayout, 0, 1, 0, 1);
            } else {
                vulkanTransitionImageLayout(cmd, sourceImage, fallbackLayout,
                    fallbackRestoreLayout, fallbackBarrierAspect);
                fallbackLayout = fallbackRestoreLayout;
            }

            // Read as an ordinary sampled texture (its view's aspect is colour even for depth), so it
            // ends in the generic shader-read layout.
            dst->transitionLayout(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        };

        Texture* colorSource = source && source->colorBufferCount() > 0
            ? source->getColorBuffer(0) : nullptr;
        VkImage swapchainImage = _swapchainImageIndex < _swapchainImages.size()
            ? _swapchainImages[_swapchainImageIndex] : VK_NULL_HANDLE;
        copyAspect(colorSource, colorDestination, VK_IMAGE_ASPECT_COLOR_BIT,
            swapchainImage, _swapchainImageLayout,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        Texture* depthSource = source ? source->depthBuffer() : nullptr;
        copyAspect(depthSource, depthDestination, VK_IMAGE_ASPECT_DEPTH_BIT,
            _depthImage, _depthImageLayout,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    }

    void VulkanGraphicsDevice::generateMipmaps(Texture* texture)
    {
        if (!recording() || _dynamicRenderingActive || !texture) return;
        auto* impl = dynamic_cast<gpu::VulkanTexture*>(texture->impl());
        if (impl) {
            impl->generateMipmaps(currentCommandBuffer(), 0, impl->arrayLayers());
        }
    }

    void VulkanGraphicsDevice::setTransformUniforms(
        const Matrix4& viewProjection, const Matrix4& model, const float ditherId)
    {
        // Matrix4 is 64 bytes of column-major floats on every SIMD backend: copied as raw bytes.
        static_assert(sizeof(Matrix4) == 64, "Matrix4 must be 64 bytes");
        memcpy(_pushConstants.viewProjection, &viewProjection, sizeof(Matrix4));
        memcpy(_pushConstants.model, &model, sizeof(Matrix4));
        // The dither offset rides in column 0's w (see GraphicsDevice::setTransformUniforms).
        _pushConstants.model[3] = ditherId;
        _pushConstantsDirty = true;
    }

    void VulkanGraphicsDevice::setDynamicBatchPalette(
        const void* data, const size_t size, const uint64_t /*contentVersion*/)
    {
        // One copy per draw: each draw's descriptor set names its own offset.
        _pendingPaletteOffset.reset();
        _pendingPaletteSize = 0;
        // No frame is recording in a precompile pass: nothing may take ring memory.
        if (!data || size == 0 || _precompilePass) {
            return;
        }
        _pendingPaletteOffset = allocateUniform(data, size);
        if (_pendingPaletteOffset) {
            _pendingPaletteSize = size;
        }
    }

    void VulkanGraphicsDevice::setMorphState(
        const std::shared_ptr<VertexBuffer>& deltaBuffer,
        const void* params, const size_t paramsSize)
    {
        _pendingMorphDeltaBuffer.reset();
        _pendingMorphParamsOffset.reset();
        _pendingMorphParamsSize = 0;
        if (!deltaBuffer || !params || paramsSize == 0 || _precompilePass) {
            return;
        }
        const auto offset = allocateUniform(params, paramsSize);
        if (!offset) {
            return;
        }
        _pendingMorphDeltaBuffer = deltaBuffer;
        _pendingMorphParamsOffset = offset;
        _pendingMorphParamsSize = paramsSize;
    }

    void VulkanGraphicsDevice::setClusterBuffers(
        const void* lightData, const size_t lightSize,
        const void* cellData, const size_t cellSize)
    {
        _clusterLightOffset.reset();
        _clusterCellOffset.reset();
        if (_precompilePass) {
            return;
        }
        _clusterLightSize = _clusterCellSize = 0;
        if (!lightData || lightSize == 0 || !cellData || cellSize == 0) return;
        _clusterLightOffset = allocateUniform(lightData, lightSize);
        std::vector<uint32_t> expandedCells(cellSize);
        const auto* bytes = static_cast<const uint8_t*>(cellData);
        for (size_t i = 0; i < cellSize; ++i) expandedCells[i] = bytes[i];
        _clusterCellOffset = allocateUniform(expandedCells.data(),
            expandedCells.size() * sizeof(uint32_t));
        if (_clusterLightOffset && _clusterCellOffset) {
            _clusterLightSize = lightSize;
            _clusterCellSize = expandedCells.size() * sizeof(uint32_t);
        } else {
            _clusterLightOffset.reset();
            _clusterCellOffset.reset();
        }
    }

    void VulkanGraphicsDevice::setClusterGridParams(
        const float* boundsMin, const float* boundsRange,
        const float* cellsCountByBoundsSize, const int cellsX,
        const int cellsY, const int cellsZ, const int maxLightsPerCell,
        const int numClusteredLights)
    {
        for (int i = 0; i < 3; ++i) {
            _lightingUbo.clusterBoundsMin[i] = boundsMin ? boundsMin[i] : 0.0f;
            _lightingUbo.clusterBoundsRange[i] = boundsRange ? boundsRange[i] : 0.0f;
            _lightingUbo.clusterCellsCountByBoundsSize[i] =
                cellsCountByBoundsSize ? cellsCountByBoundsSize[i] : 0.0f;
        }
        _lightingUbo.clusterParams[0] = std::max(cellsX, 0);
        _lightingUbo.clusterParams[1] = std::max(cellsY, 0);
        _lightingUbo.clusterParams[2] = std::max(cellsZ, 0);
        _lightingUbo.clusterParams[3] = std::max(maxLightsPerCell, 0);
        _lightingUbo.clusterParams2[0] = std::max(numClusteredLights, 0);
        _lightingNeedsUpload = true;
    }

    void VulkanGraphicsDevice::setAtmosphereUniforms(
        const void* data, const size_t size)
    {
        // The atmosphere vec4s are contiguous in the block and laid out as AtmosphereUniforms; a short
        // block writes its prefix only. Sized from the block's own span, not to the struct's end, so
        // a member appended after it is never overwritten.
        constexpr size_t kAtmosphereBytes =
            offsetof(VulkanLightingUBO, atmoCameraAltitudeAndParams) +
            sizeof(VulkanLightingUBO::atmoCameraAltitudeAndParams) -
            offsetof(VulkanLightingUBO, atmoPlanetCenterAndRadius);
        static_assert(kAtmosphereBytes == 96);
        if (!data || size == 0 || size > kAtmosphereBytes) {
            return;
        }
        std::memcpy(&_lightingUbo.atmoPlanetCenterAndRadius, data, size);
        _lightingNeedsUpload = true;
    }

    void VulkanGraphicsDevice::setLightingUniforms(const Color& ambientColor,
        const std::vector<GpuLightData>& lights, const Vector3& cameraPosition,
        bool enableNormalMaps, float exposure, const FogParams& fogParams,
        const ShadowParams& shadowParams, int toneMapping,
        const Vector3* ambientSH, const Matrix4* viewProjection, const uint32_t meshLightMask)
    {
        // Values decided in deriveLighting; this only lays them out (AGENTS.md, lighting block).
        constexpr uint32_t kMaxLights = 8;
        auto& ubo = _lightingUbo;
        const DerivedLighting derived = deriveLighting(ambientColor, lights, kMaxLights,
            fogParams, shadowParams, ambientSH, viewProjection, meshLightMask);
        LightingBlockTextures textures;
        packLightingBlock(ubo, textures, derived, shadowParams, cameraPosition, exposure, toneMapping,
            enableNormalMaps);
        // Bound in draw(): the directional slots at set 3 bindings 1 and 22.
        _shadowMapTexture = textures.shadowMap[0];
        _shadowMapTexture1 = textures.shadowMap[1];
        _localShadowTexture0 = textures.localShadowMap[0];
        _localShadowTexture1 = textures.localShadowMap[1];
        _localShadowVsm0 = textures.localVsm[0];
        _localShadowVsm1 = textures.localVsm[1];
        _omniShadowCube0 = textures.omniShadowCube[0];
        _omniShadowCube1 = textures.omniShadowCube[1];
        _cookieTexture2D0 = textures.cookie2D[0];
        _cookieTexture2D1 = textures.cookie2D[1];
        _cookieTextureCube0 = textures.cookieCube[0];
        _cookieTextureCube1 = textures.cookieCube[1];

        // Grab availability: refraction needs only the colour grab, SSR the depth too; without the
        // flags the shader would sample the white fallbacks.
        _lightingUbo.cameraNearFar[2] = sceneColorMap() ? 1.0f : 0.0f;
        _lightingUbo.cameraNearFar[3] = sceneDepthGrabMap() ? 1.0f : 0.0f;

        // Blurred planar reflection: zw flag which reflection textures are bound, since an unbound
        // separate image samples as white rather than reading as absent.
        {
            const float viewportWidth = static_cast<float>(vw());
            const float viewportHeight = static_cast<float>(vh());
            _lightingUbo.screenInvResolution[0] =
                viewportWidth > 0.0f ? 1.0f / viewportWidth : 0.0f;
            _lightingUbo.screenInvResolution[1] =
                viewportHeight > 0.0f ? 1.0f / viewportHeight : 0.0f;
            _lightingUbo.screenInvResolution[2] = viewportWidth;
            _lightingUbo.screenInvResolution[3] = viewportHeight;

            const auto& rbp = reflectionBlurParams();
            _lightingUbo.reflectionParams[0] = rbp.intensity;
            _lightingUbo.reflectionParams[1] = rbp.blurAmount;
            _lightingUbo.reflectionParams[2] = rbp.fadeStrength;
            _lightingUbo.reflectionParams[3] = rbp.angleFade;
            _lightingUbo.reflectionFadeColor[0] = rbp.fadeColor.r;
            _lightingUbo.reflectionFadeColor[1] = rbp.fadeColor.g;
            _lightingUbo.reflectionFadeColor[2] = rbp.fadeColor.b;
            _lightingUbo.reflectionFadeColor[3] = 0.0f;
            _lightingUbo.reflectionDepthParams[0] = rbp.planeDistance;
            _lightingUbo.reflectionDepthParams[1] =
                rbp.heightRange > 0.001f ? rbp.heightRange : 0.001f;
            _lightingUbo.reflectionDepthParams[2] = reflectionMap() ? 1.0f : 0.0f;
            _lightingUbo.reflectionDepthParams[3] =
                reflectionDepthMap() ? 1.0f : 0.0f;
        }

        _lightingNeedsUpload = true;
    }

    void VulkanGraphicsDevice::setReflectionProbeUniforms(
        Texture* cubemap, const Vector3& boxMin, const Vector3& boxMax,
        const bool boxProjection, const float intensity, const float maxLod)
    {
        _reflectionProbeTexture = cubemap;
        boxMin.store(_lightingUbo.reflectionProbeBoxMin);
        boxMax.store(_lightingUbo.reflectionProbeBoxMax);
        ((boxMin + boxMax) * 0.5f).store(_lightingUbo.reflectionProbePosition);
        _lightingUbo.reflectionProbeParams[0] = boxProjection ? 1.0f : 0.0f;
        _lightingUbo.reflectionProbeParams[1] = intensity;
        _lightingUbo.reflectionProbeParams[2] = maxLod;
        // w: the cube stores linear colours (an HDR probe), read without the sRGB decode.
        _lightingUbo.reflectionProbeParams[3] = cubemap && isFloatPixelFormat(cubemap->format()) ? 1.0f : 0.0f;
        _lightingNeedsUpload = true;
    }

    void VulkanGraphicsDevice::setEnvironmentUniforms(
        Texture* envAtlas, float skyboxIntensity, float skyboxMip,
        const Vector3& skyDomeCenter, bool isDome, Texture* skyboxCubeMap)
    {
        _envAtlasTexture = envAtlas;
        _skyboxCubeTexture = skyboxCubeMap;

        // skyParams2: xyz = dome center, w = flags (bit0 cubemap, bit1 dome).
        skyDomeCenter.store(_lightingUbo.skyParams2);
        _lightingUbo.skyParams2[3] = static_cast<float>(
            (skyboxCubeMap ? 1u : 0u) | (isDome ? 2u : 0u));

        _lightingUbo.envParams[0] = skyboxIntensity;
        _lightingUbo.envParams[1] = envAtlas ? 1.0f : 0.0f;
        if (envAtlas || skyboxCubeMap) {
            _lightingUbo.envParams[2] = static_cast<float>(sceneEnvEncodingOf(envAtlas, skyboxCubeMap));
        }
        _lightingUbo.envParams[3] = skyboxMip;

        _lightingNeedsUpload = true;
    }

    void VulkanGraphicsDevice::setDitherJitter(const Vector4& jitter)
    {
        float value[4];
        jitter.store(value);
        if (std::memcmp(value, _lightingUbo.ditherJitter, sizeof(value)) != 0) {
            std::memcpy(_lightingUbo.ditherJitter, value, sizeof(value));
            _lightingNeedsUpload = true;
        }
    }

    void VulkanGraphicsDevice::setUserShaderData(const UserShaderData& data)
    {
        if (std::memcmp(data.values, _lightingUbo.userData, sizeof(data.values)) != 0) {
            std::memcpy(_lightingUbo.userData, data.values, sizeof(data.values));
            _lightingNeedsUpload = true;
        }
        _userShaderTexture = data.texture;
    }

    void VulkanGraphicsDevice::setProbeVolumeData(const ProbeVolumeBlock& block)
    {
        if (std::memcmp(&block, &_lightingUbo.probeVolume, sizeof(block)) != 0) {
            _lightingUbo.probeVolume = block;
            _lightingNeedsUpload = true;
        }
    }

    void VulkanGraphicsDevice::setSkyboxRotation(const Quaternion& rotation)
    {
        const Matrix4 r = Matrix4::trs(Vector3(0.0f), rotation, Vector3(1.0f));
        float columns[12];
        for (int i = 0; i < 3; ++i) {
            const Vector4 c = r.getColumn(i);
            columns[i * 4 + 0] = c.getX();
            columns[i * 4 + 1] = c.getY();
            columns[i * 4 + 2] = c.getZ();
            columns[i * 4 + 3] = 0.0f;
        }
        // w of the first column flags a rotation, so an unrotated sky skips the multiply.
        const bool identity = columns[0] == 1.0f && columns[5] == 1.0f && columns[10] == 1.0f;
        columns[3] = identity ? 0.0f : 1.0f;
        if (std::memcmp(columns, _lightingUbo.skyboxRotation, sizeof(columns)) != 0) {
            std::memcpy(_lightingUbo.skyboxRotation, columns, sizeof(columns));
            _lightingNeedsUpload = true;
        }
    }
}

#endif // VISUTWIN_HAS_VULKAN

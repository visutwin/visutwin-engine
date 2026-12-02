// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
// What the OpenXR backend needs from the graphics API a device renders with: the binding
// the session is created with, and engine render targets over the runtime's swapchain
// images. One implementation per graphics backend.
#pragma once

#ifdef VISUTWIN_XR_OPENXR

#include <memory>
#include <string>
#include <vector>

#include <openxr/openxr.h>

namespace visutwin::canvas
{
    class GraphicsDevice;
    struct GraphicsDeviceOptions;
    class RenderTarget;
    class Texture;

    /// Enabled where the runtime has them: the Vulkan binding needs the format list to draw an sRGB
    /// swapchain through a linear view (a mutable-format usage alone is not enough everywhere).
    inline constexpr const char* kOpenXrOptionalExtensions[] = {"XR_KHR_vulkan_swapchain_format_list"};

    /// One image of a runtime swapchain as the engine draws into it.
    struct OpenXrSwapchainImage
    {
        std::shared_ptr<Texture> texture;
        std::shared_ptr<RenderTarget> target;
    };

    class OpenXrGraphics
    {
    public:
        virtual ~OpenXrGraphics() = default;

        /// The instance extension of the binding (XR_KHR_metal_enable ...).
        [[nodiscard]] virtual const char* extensionName() const = 0;

        /// The enabled instance extensions, told once before anything below is asked.
        virtual void extensionsEnabled(const std::vector<std::string>& /*extensions*/) {}

        /// A structure to chain into XrSwapchainCreateInfo::next for a swapchain of `format`,
        /// or null: valid until the next call.
        [[nodiscard]] virtual const void* swapchainCreateNext(int64_t /*format*/) { return nullptr; }

        /// Holds the engine's device against what the runtime requires.
        virtual bool checkRequirements(XrInstance instance, XrSystemId systemId, std::string& error) = 0;

        /// The XrGraphicsBinding* structure for XrSessionCreateInfo::next.
        [[nodiscard]] virtual const void* sessionBinding() = 0;

        /// The swapchain format to ask for, or 0. The forward pass writes GAMMA-encoded colour, so an
        /// sRGB format drawn through a linear view (AGENTS.md, XR).
        [[nodiscard]] virtual int64_t chooseColorFormat(const std::vector<int64_t>& runtimeFormats) const = 0;

        /// Engine targets (with a depth buffer of the engine's own, `samples` multisampled)
        /// over every image of `swapchain`.
        virtual bool wrapImages(XrSwapchain swapchain, int64_t format, int width, int height, int samples,
            const std::string& name, std::vector<OpenXrSwapchainImage>& images, std::string& error) = 0;

        /// Acquired and waited for: the engine's to draw into, in the runtime's hand-over state.
        virtual void imageAcquired(OpenXrSwapchainImage& /*image*/) {}

        /// Drawn, not yet submitted: records what puts the image back in the state the runtime expects.
        virtual void prepareRelease(OpenXrSwapchainImage& /*image*/) {}

        /// Lets go of what wrapImages took, before the swapchain is destroyed.
        virtual void releaseImages(std::vector<OpenXrSwapchainImage>& images) = 0;
    };

#ifdef VISUTWIN_HAS_METAL
    std::unique_ptr<OpenXrGraphics> createOpenXrMetalGraphics(GraphicsDevice& device);
#endif
#ifdef VISUTWIN_HAS_VULKAN
    /// Null when `device` is not the Vulkan backend's.
    std::unique_ptr<OpenXrGraphics> createOpenXrVulkanGraphics(GraphicsDevice& device);
    /// Fills the Vulkan fields of `options` from the runtime (XR_KHR_vulkan_enable): the
    /// extensions it needs and the physical device of `systemId`.
    void configureOpenXrVulkanDevice(XrInstance instance, XrSystemId systemId, GraphicsDeviceOptions& options);
    const char* openXrVulkanExtensionName();
    /// An engine texture and target over one runtime VkImage (mutable format, drawn through the
    /// linear twin of an sRGB format): wrapImages' per-image step, public for a test runtime.
    /// Empty on failure.
    OpenXrSwapchainImage wrapOpenXrVulkanImage(GraphicsDevice& device, void* image, int64_t format, int width,
        int height, int samples, const std::string& name);
#endif
}

#endif

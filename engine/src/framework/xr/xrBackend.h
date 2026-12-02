// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "xrTypes.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    struct GraphicsDeviceOptions;

    /**
     * The runtime an XR session runs on (tracking, images, display), supplied by the application.
     * A frame: waitFrame, locateViews and pollInput (update), beginFrame (before rendering), endFrame
     * (after GPU submit).
     */
    class XrBackend
    {
    public:
        virtual ~XrBackend() = default;

        [[nodiscard]] virtual const char* name() const = 0;

        /// Whether a session of the type could be started now.
        virtual bool isAvailable(XrSessionType type) = 0;

        /// Called BEFORE the device is created: an OpenXR runtime names the Vulkan extensions and GPU it
        /// needs. begin() may refuse a device created without it.
        virtual void configureGraphicsDevice(GraphicsDeviceOptions& /*options*/) {}

        /// Starts a session rendering through `device`. On failure returns false with the reason.
        virtual bool begin(const XrSessionOptions& options, GraphicsDevice& device, std::string& error) = 0;

        virtual void end() = 0;

        /// False once the runtime has ended or lost the session; the manager then ends it.
        [[nodiscard]] virtual bool running() const = 0;

        [[nodiscard]] virtual XrVisibility visibility() const { return XrVisibility::Visible; }

        /// The size in pixels of one view's target.
        [[nodiscard]] virtual std::pair<int, int> viewSize() const = 0;

        /// Blocks until the next frame should be prepared.
        virtual bool waitFrame(XrFrameTiming& timing) = 0;

        /// In the reference space at display time; false without a pose (the frame renders nothing).
        virtual bool locateViews(std::vector<XrViewState>& views) = 0;

        /// The input sources at the frame's display time.
        virtual void pollInput(std::vector<XrInputSourceState>& sources) = 0;

        /// `views x depthSlices` targets, a view's slices together, nearest first. False when there is
        /// nothing to draw into; the frame is still ended.
        virtual bool beginFrame(std::vector<XrViewTarget>& targets) = 0;

        /// Rendered, not yet submitted: the last point to record (the images back into their layout).
        virtual void finishFrame() {}

        virtual void endFrame(const XrFrameSubmission& submission) = 0;

        /// The view's last rendered image the engine can sample (the window mirror); may be null.
        [[nodiscard]] virtual Texture* viewTexture(int /*view*/, int /*slice*/) const { return nullptr; }

        /// Vibrates an input source: intensity in [0, 1], for a duration in seconds.
        virtual void pulse(uint32_t /*inputSourceId*/, float /*intensity*/, float /*seconds*/) {}
    };
}

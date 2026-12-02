// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.02.2026
//
#pragma once

#include <memory>

#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class Camera;
    class RenderTarget;

    /**
     * Copies the post-opaque scene depth into a sampleable texture, published as the device's
     * sceneDepthGrabMap for SSR. Standalone it copies from the camera's target and also publishes
     * the scene depth map; with setSource() (inside a camera frame) it only makes the copy.
     */
    class RenderPassDepthGrab : public RenderPass
    {
    public:
        RenderPassDepthGrab(const std::shared_ptr<GraphicsDevice>& device, Camera* camera)
            : RenderPass(device), _camera(camera) {}

        /// Copy from this render target instead of the camera's (camera-frame mode).
        void setSource(const std::shared_ptr<RenderTarget>& source) { _source = source; }

        /// Withdraws the published pointer, as RenderPassColorGrab's destructor does.
        ~RenderPassDepthGrab();

        void before() override;
        void execute() override;

    private:
        Camera* _camera = nullptr;
        std::shared_ptr<RenderTarget> _source;

        // Resized with the source.
        std::shared_ptr<Texture> _grabTexture;
        bool _warnedNoDepthTexture = false;
    };
}

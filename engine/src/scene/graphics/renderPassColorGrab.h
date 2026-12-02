// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.12.2025
//
#pragma once

#include <memory>

#include "gaussianMipmaps.h"
#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class Camera;

    /**
     * Grabs a colour buffer, published as the device's scene colour map and on the camera's handle.
     */
    class RenderPassColorGrab : public RenderPass
    {
    public:
        RenderPassColorGrab(const std::shared_ptr<GraphicsDevice>& device, Camera* camera)
            : RenderPass(device), _gaussianMipmaps(device), _camera(camera) {}

        /// Gamma-encoded (a camera rendering to its target) or linear (a camera frame's HDR scene).
        void setGamma(const bool gamma) { _gamma = gamma; }

        /// Withdraws the published pointer: the device holds a raw pointer to the grab texture, and grab
        /// passes are routinely destroyed (request withdrawn, camera frame rebuilt).
        ~RenderPassColorGrab();

        std::shared_ptr<RenderTarget> source() const { return _source; }

        void setSource(const std::shared_ptr<RenderTarget>& source) { _source = source; }

        /// Null before the first run; reallocated when the source resizes.
        Texture* texture() const { return _grabTexture.get(); }

        void prepareShaders() override;
        void execute() override;

    private:
        GaussianMipmapGenerator _gaussianMipmaps;

        // Null publishes no handle.
        Camera* _camera = nullptr;
        bool _gamma = true;

        std::shared_ptr<RenderTarget> _source = nullptr;

        // Resized with the source.
        std::shared_ptr<Texture> _grabTexture;
    };
}

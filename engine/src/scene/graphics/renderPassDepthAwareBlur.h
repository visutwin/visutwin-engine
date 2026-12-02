// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#pragma once

#include <memory>

#include "renderPassShaderQuad.h"

namespace visutwin::canvas
{
    class CameraComponent;

    /**
     * A bilateral depth-aware blur, for the SSAO output.
     */
    class RenderPassDepthAwareBlur : public RenderPassShaderQuad
    {
    public:
        RenderPassDepthAwareBlur(const std::shared_ptr<GraphicsDevice>& device,
            Texture* sourceTexture, CameraComponent* cameraComponent, bool horizontal);

        void execute() override;
        void prepareShaders() override;

    private:
        Texture* _sourceTexture = nullptr;
        CameraComponent* _cameraComponent = nullptr;
        bool _horizontal = true;
    };
}

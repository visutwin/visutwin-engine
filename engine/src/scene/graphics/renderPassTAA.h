// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#pragma once

#include <array>

#include "renderPassShaderQuad.h"

namespace visutwin::canvas
{
    class CameraComponent;

    class RenderPassTAA : public RenderPassShaderQuad
    {
    public:
        /// With `upscale` the history has the OUTPUT resolution (setOutputSize).
        RenderPassTAA(const std::shared_ptr<GraphicsDevice>& device, Texture* sourceTexture, CameraComponent* cameraComponent,
            bool upscale = false);

        void before() override;
        void execute() override;
        void prepareShaders() override;
        void frameUpdate() override;

        std::shared_ptr<Texture> update();
        std::shared_ptr<Texture> historyTexture() const { return _historyTexture; }
        bool historyValid() const { return _historyValid; }
        void setSourceTexture(Texture* sourceTexture) { _sourceTexture = sourceTexture; }
        void setDepthTexture(Texture* depthTexture) { _depthTexture = depthTexture; }
        void setHighQuality(const bool value) { _highQuality = value; }
        /// Finds a moved surface's history by the camera's motion-vector map in frames that have one of
        /// the source's size; otherwise resolves as if off.
        void setUseMotionVectors(const bool value) { _useMotionVectors = value; }
        [[nodiscard]] bool upscale() const { return _upscale; }
        /// Upscaling: the size of what the frame composes into, which the history takes.
        void setOutputSize(int width, int height);
        /// The exposure compose displays with (1 under NONE): the history is blended at it.
        void setDisplayExposure(const float value) { _displayExposure = value; }

    private:
        void setup();

        int _historyIndex = 0;
        Texture* _sourceTexture = nullptr;
        Texture* _depthTexture = nullptr;
        CameraComponent* _cameraComponent = nullptr;
        bool _highQuality = true;
        bool _historyValid = false;
        bool _upscale = false;
        bool _useMotionVectors = false;
        // The variant reading the motion map, created with the plain one once it is asked for.
        std::shared_ptr<Shader> _plainShader;
        std::shared_ptr<Shader> _motionShader;
        float _displayExposure = 1.0f;

        std::array<std::shared_ptr<Texture>, 2> _historyTextures{};
        std::array<std::shared_ptr<RenderTarget>, 2> _historyRenderTargets{};
        std::shared_ptr<Texture> _historyTexture;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
// TAA through the platform's temporal scaler (GraphicsDevice::createTemporalUpscaler: MetalFX on
// Metal), the resolve TaaEffect uses under TaaSettings::platformScaler. Two passes: a quad writing
// every pixel's motion (the program upscale-motion), then this one, which has no target and records
// the scaler between device passes into an output texture of the output size.
//
#pragma once

#include <memory>

#include "platform/graphics/constants.h"
#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class RenderPassShaderQuad;
    class Texture;
    class TemporalUpscaler;

    class RenderPassTemporalUpscale final : public RenderPass
    {
    public:
        RenderPassTemporalUpscale(const std::shared_ptr<GraphicsDevice>& device, CameraComponent* camera);
        ~RenderPassTemporalUpscale() override;

        /// Runs before this pass, in the same stage.
        [[nodiscard]] std::shared_ptr<RenderPass> motionPass() const;

        /// Makes the motion texture, the output and the scaler for these inputs and this output size,
        /// keeping what already fits. False when the platform refuses them (then nothing is resolved).
        bool prepare(Texture* color, Texture* depth, int outputWidth, int outputHeight);

        /// The depth last prepared with.
        [[nodiscard]] Texture* depth() const { return _depth; }

        /// Of the size last prepared; what the frame reads after this pass.
        [[nodiscard]] Texture* output() const { return _output.get(); }

        void setUseMotionVectors(bool value);
        /// The exposure compose displays with (1 under NONE): the scaler blends at it.
        void setDisplayExposure(const float value) { _displayExposure = value; }

        void execute() override;

    private:
        class MotionPass;

        CameraComponent* _camera = nullptr;
        std::shared_ptr<MotionPass> _motionPass;
        std::shared_ptr<Texture> _output;
        std::unique_ptr<TemporalUpscaler> _upscaler;
        Texture* _color = nullptr;
        Texture* _depth = nullptr;
        // What the scaler was made for.
        PixelFormat _colorFormat = PixelFormat::PIXELFORMAT_RGBA8;
        PixelFormat _depthFormat = PixelFormat::PIXELFORMAT_RGBA8;
        int _inputWidth = 0;
        int _inputHeight = 0;
        bool _reset = true;
        float _displayExposure = 1.0f;
    };
}

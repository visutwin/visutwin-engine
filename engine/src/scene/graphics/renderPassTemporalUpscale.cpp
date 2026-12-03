// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
#include "renderPassTemporalUpscale.h"

#include <algorithm>

#include "colorTarget.h"
#include "core/math/matrix4.h"
#include "framework/components/camera/cameraComponent.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/temporalUpscaler.h"
#include "platform/graphics/texture.h"
#include "renderPassShaderQuad.h"
#include "scene/camera.h"
#include "scene/renderer/motionVectorDraw.h"

namespace visutwin::canvas
{
    namespace
    {
        struct UpscaleMotionUniforms
        {
            float previousClipFromClip[16];
            float params[4];
        };
    }

    class RenderPassTemporalUpscale::MotionPass final : public RenderPassShaderQuad
    {
    public:
        MotionPass(const std::shared_ptr<GraphicsDevice>& device, CameraComponent* camera)
            : RenderPassShaderQuad(device), _camera(camera)
        {
            // Read by texel: a filtered motion would mix a mover's motion with its background's.
            TextureOptions options;
            options.name = "UpscaleMotion";
            options.width = 4;
            options.height = 4;
            options.format = PixelFormat::PIXELFORMAT_RG32F;
            options.mipmaps = false;
            options.minFilter = FilterMode::FILTER_NEAREST;
            options.magFilter = FilterMode::FILTER_NEAREST;
            _texture = std::make_shared<Texture>(device.get(), options);
            _texture->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
            _texture->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);
            RenderTargetOptions targetOptions;
            targetOptions.graphicsDevice = device.get();
            targetOptions.colorBuffer = _texture.get();
            targetOptions.depth = false;
            targetOptions.stencil = false;
            targetOptions.name = "UpscaleMotionTarget";
            _target = device->createRenderTarget(targetOptions);
            init(_target);
        }

        [[nodiscard]] Texture* texture() const { return _texture.get(); }

        void resize(const int width, const int height)
        {
            if (static_cast<int>(_texture->width()) != width || static_cast<int>(_texture->height()) != height) {
                _target->resize(width, height);
            }
        }

        void setDepth(Texture* depth) { _depth = depth; }
        void setUseMotionVectors(const bool value) { _useMotionVectors = value; }

        void prepareShaders() override
        {
            if (!shader()) {
                useSlangShader("upscale-motion");
            }
        }

        void execute() override
        {
            const auto gd = device();
            Camera* camera = _camera ? _camera->camera() : nullptr;
            if (!gd || !camera || !_depth) {
                return;
            }
            prepareShaders();

            UpscaleMotionUniforms uniforms{};
            const Matrix4 previous = motionPreviousClipFromWorld(camera->viewProjectionPrevious(), camera->jitters());
            (previous * camera->viewProjectionInverse()).store(uniforms.previousClipFromClip);

            // This frame's motion-vector map, held for the draw, while it holds anything of this size.
            std::shared_ptr<Texture> map;
            const int frame = gd->renderVersion();
            if (_useMotionVectors && camera->motionVectorDraws(frame) > 0) {
                map = camera->motionVectorMap(frame);
                if (map && (map->width() != _texture->width() || map->height() != _texture->height())) {
                    map.reset();
                }
            }
            uniforms.params[0] = map ? 1.0f : 0.0f;

            setQuadTextureBinding(0, _depth);
            setQuadTextureBinding(1, map.get());
            setQuadUniforms(uniforms);
            RenderPassShaderQuad::execute();
        }

    private:
        CameraComponent* _camera = nullptr;
        std::shared_ptr<Texture> _texture;
        std::shared_ptr<RenderTarget> _target;
        Texture* _depth = nullptr;
        bool _useMotionVectors = true;
    };

    namespace
    {
        std::shared_ptr<Texture> createOutput(GraphicsDevice* device, const int width, const int height)
        {
            TextureOptions options;
            options.name = "TemporalUpscaleOutput";
            options.width = static_cast<uint32_t>(width);
            options.height = static_cast<uint32_t>(height);
            options.format = PixelFormat::PIXELFORMAT_RGBA16F;
            options.mipmaps = false;
            options.minFilter = FilterMode::FILTER_LINEAR;
            options.magFilter = FilterMode::FILTER_LINEAR;
            // The scaler writes it from a kernel.
            options.storage = true;
            auto texture = std::make_shared<Texture>(device, options);
            texture->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
            texture->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);
            return texture;
        }
    }

    RenderPassTemporalUpscale::RenderPassTemporalUpscale(const std::shared_ptr<GraphicsDevice>& device,
        CameraComponent* camera)
        : RenderPass(device), _camera(camera)
    {
        _motionPass = std::make_shared<MotionPass>(device, camera);
    }

    RenderPassTemporalUpscale::~RenderPassTemporalUpscale() = default;

    std::shared_ptr<RenderPass> RenderPassTemporalUpscale::motionPass() const
    {
        return _motionPass;
    }

    void RenderPassTemporalUpscale::setUseMotionVectors(const bool value)
    {
        _motionPass->setUseMotionVectors(value);
    }

    bool RenderPassTemporalUpscale::prepare(Texture* color, Texture* depth, const int outputWidth,
        const int outputHeight)
    {
        _color = color;
        _depth = depth;
        _motionPass->setDepth(depth);
        const auto gd = device();
        if (!gd || !color || !depth || outputWidth <= 0 || outputHeight <= 0) {
            return false;
        }
        const int inputWidth = static_cast<int>(color->width());
        const int inputHeight = static_cast<int>(color->height());
        const bool outputFits = _output && static_cast<int>(_output->width()) == outputWidth &&
            static_cast<int>(_output->height()) == outputHeight;
        if (_upscaler && outputFits && inputWidth == _inputWidth && inputHeight == _inputHeight &&
            color->format() == _colorFormat && depth->format() == _depthFormat) {
            return true;
        }

        _upscaler.reset();
        _motionPass->resize(inputWidth, inputHeight);
        // A new texture rather than a resize: the scaler writes it as storage, which a resize does
        // not reallocate.
        if (!outputFits) {
            _output = createOutput(gd.get(), outputWidth, outputHeight);
        }
        TemporalUpscalerDesc desc;
        desc.color = color;
        desc.depth = depth;
        desc.motion = _motionPass->texture();
        desc.output = _output.get();
        desc.inputWidth = inputWidth;
        desc.inputHeight = inputHeight;
        desc.outputWidth = outputWidth;
        desc.outputHeight = outputHeight;
        _upscaler = gd->createTemporalUpscaler(desc);
        _inputWidth = inputWidth;
        _inputHeight = inputHeight;
        _colorFormat = color->format();
        _depthFormat = depth->format();
        _reset = true;
        return _upscaler != nullptr;
    }

    void RenderPassTemporalUpscale::execute()
    {
        const auto gd = device();
        Camera* camera = _camera ? _camera->camera() : nullptr;
        if (!gd || !camera || !_upscaler || !gd->frameRenderable()) {
            return;
        }

        // The projection's offset moves the image by -offset in NDC x and +offset in pixels down.
        const auto& jitters = camera->jitters();
        TemporalUpscaleInputs inputs;
        inputs.color = _color;
        inputs.depth = _depth;
        inputs.motion = _motionPass->texture();
        inputs.output = _output.get();
        inputs.jitterX = -jitters[0] * 0.5f * static_cast<float>(_inputWidth);
        inputs.jitterY = jitters[1] * 0.5f * static_cast<float>(_inputHeight);
        inputs.exposure = _displayExposure;
        inputs.reset = _reset;
        if (_upscaler->encode(inputs)) {
            _reset = false;
        }
    }
}

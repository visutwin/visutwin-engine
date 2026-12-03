// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 15.10.2026
//
#include "taaEffect.h"

#include <algorithm>
#include <cmath>

#include "framework/components/camera/cameraComponent.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/texture.h"
#include "renderPassTAA.h"
#include "renderPassTemporalUpscale.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    TaaEffect::TaaEffect(CameraComponent* camera)
        : CameraFrameEffect("taa", {FrameResource::Depth}), _camera(camera)
    {
    }

    TaaEffect::~TaaEffect() = default;

    bool TaaEffect::active() const
    {
        return enabled() && _camera && _camera->taa().enabled;
    }

    float TaaEffect::cameraJitter() const
    {
        return _camera ? std::max(_camera->taa().jitter, 0.0f) : 0.0f;
    }

    void TaaEffect::createPasses(const CameraFrameEffectResources& resources, CameraFrameEffectPasses& passes)
    {
        const bool upscale = _camera && _camera->taa().upscale;
        const bool platform = _camera && _camera->taa().platformScaler;
        if (!platform) {
            _platformRefused = false;
        }
        if (platform && !_platformRefused && resources.device && resources.device->supportsTemporalUpscaler() &&
            resources.sceneColor) {
            if (!_platformPass) {
                _platformPass = std::make_shared<RenderPassTemporalUpscale>(resources.device, _camera);
            }
            // Asked here, at the scale the frame renders at, so a refusal falls back before anything
            // reads the output.
            const float scale = std::max(_camera->rendering().renderTargetScale, 0.25f);
            const int width = static_cast<int>(resources.sceneColor->width());
            const int height = static_cast<int>(resources.sceneColor->height());
            const int outputWidth = upscale ? std::max(static_cast<int>(std::lround(width / scale)), 1) : width;
            const int outputHeight = upscale ? std::max(static_cast<int>(std::lround(height / scale)), 1) : height;
            if (_platformPass->prepare(resources.sceneColor, resources.depth, outputWidth, outputHeight)) {
                _pass.reset();
                update();
                passes.resolve.push_back(_platformPass->motionPass());
                passes.resolve.push_back(_platformPass);
                return;
            }
            spdlog::warn("TAA: the platform's temporal scaler refused this frame; the engine's TAA resolves it");
            _platformRefused = true;
        }
        _platformPass.reset();

        // The history survives rebuilds: a kept pass takes the new scene colour and depth.
        if (!_pass || _pass->upscale() != upscale) {
            _pass = std::make_shared<RenderPassTAA>(resources.device, resources.sceneColor, _camera, upscale);
        } else {
            _pass->setSourceTexture(resources.sceneColor);
        }
        _pass->setDepthTexture(resources.depth);
        _pass->setDisplayExposure(_displayExposure);
        update();
        passes.resolve.push_back(_pass);
    }

    void TaaEffect::destroyPasses()
    {
        // Released only once TAA is off: a rebuild for anything else keeps the history.
        if (!active()) {
            _pass.reset();
            _platformPass.reset();
        }
    }

    void TaaEffect::update()
    {
        if (_pass && _camera) {
            _pass->setHighQuality(_camera->taa().highQuality);
            _pass->setUseMotionVectors(_camera->taa().motionVectors);
        }
        if (_platformPass && _camera) {
            _platformPass->setUseMotionVectors(_camera->taa().motionVectors);
            _platformPass->setDisplayExposure(_displayExposure);
        }
    }

    void TaaEffect::resolveScene(CameraFrameEffectScene& scene)
    {
        if (_platformPass) {
            const bool upscale = _camera && _camera->taa().upscale &&
                scene.outputWidth > 0 && scene.outputHeight > 0;
            const int width = upscale ? scene.outputWidth : scene.width;
            const int height = upscale ? scene.outputHeight : scene.height;
            // A refusal at this frame's exact sizes leaves the scene unresolved.
            if (_platformPass->prepare(scene.texture, _platformPass->depth(), width, height)) {
                scene.texture = _platformPass->output();
                scene.width = width;
                scene.height = height;
            }
            return;
        }
        if (!_pass) {
            return;
        }
        // The history is double buffered and is the resolved scene; before the first resolve the frame
        // reads the scene itself.
        _pass->setSourceTexture(scene.texture);
        // Upscaling, the history and so the resolved scene have the output's resolution.
        if (_pass->upscale() && scene.outputWidth > 0 && scene.outputHeight > 0) {
            _pass->setOutputSize(scene.outputWidth, scene.outputHeight);
        }
        const auto history = _pass->update();
        if (_pass->historyValid() && history) {
            scene.texture = history.get();
            if (_pass->upscale()) {
                scene.width = static_cast<int>(history->width());
                scene.height = static_cast<int>(history->height());
            }
        }
    }

    void TaaEffect::setDisplayExposure(const float value)
    {
        _displayExposure = value;
        if (_pass) {
            _pass->setDisplayExposure(value);
        }
        if (_platformPass) {
            _platformPass->setDisplayExposure(value);
        }
    }
}

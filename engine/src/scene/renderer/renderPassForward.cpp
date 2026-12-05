// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.02.2026
//
#include "renderPassForward.h"

#include <algorithm>

#include <cassert>
#include <unordered_map>

#include "localShadowFace.h"
#include "renderer.h"
#include "spdlog/spdlog.h"
#include "scene/composition/layerComposition.h"
#include "scene/scene.h"

namespace visutwin::canvas
{
    RenderPassForward::RenderPassForward(const std::shared_ptr<GraphicsDevice>& device,
        LayerComposition* layerComposition, Scene* scene, Renderer* renderer, CameraComponent* camera)
        : RenderPass(device), _layerComposition(layerComposition), _scene(scene), _renderer(renderer),
          _camera(camera)
    {
        _name = "RenderPassForward";
    }

    void RenderPassForward::addRenderAction(RenderAction* renderAction)
    {
        if (!renderAction) {
            return;
        }
        if (renderAction->camera != _camera) {
            assert(false && "RenderPassForward: a render action of another camera");
            spdlog::error("RenderPassForward: refused a render action of another camera");
            return;
        }
        _renderActions.push_back(renderAction);
    }

    void RenderPassForward::addLayer(Layer* layer, const bool transparent, const bool autoClears)
    {
        if (!layer || !_camera) {
            return;
        }
        if (!_camera->rendersLayer(layer->id())) {
            spdlog::warn("RenderPassForward::addLayer: the camera does not render layer '{}'", layer->name());
        }
        auto action = std::make_unique<RenderAction>();
        action->camera = _camera;
        action->layer = layer;
        action->transparent = transparent;
        action->renderTarget = renderTarget();
        if (autoClears) {
            action->setupClears(_renderActions.empty() ? _camera : nullptr, layer);
        }
        _renderActions.push_back(action.get());
        _ownedActions.push_back(std::move(action));
    }

    void RenderPassForward::updateClears()
    {
        if (_renderActions.empty()) {
            return;
        }

        const auto* ra = _renderActions.front();
        const auto* cameraComp = ra ? ra->camera : nullptr;
        const auto* camera = cameraComp ? cameraComp->camera() : nullptr;
        if (!camera) {
            return;
        }

        // Clear flags precomputed on the first render action.
        const bool clearColor = ra->clearColor;
        const bool clearDepth = ra->clearDepth;
        const bool clearStencil = ra->clearStencil;

        // A view that is a layer over other views is cleared to nothing, whatever the camera clears to.
        const bool layerView = _viewIndex >= 0 && static_cast<size_t>(_viewIndex) < camera->views().size() &&
            !camera->views()[static_cast<size_t>(_viewIndex)].background;
        if (layerView) {
            const Color transparent(0.0f, 0.0f, 0.0f, 0.0f);
            setClearColor(&transparent);
        } else if (clearColor) {
            const auto clear = camera->clearColor();
            setClearColor(&clear);
            // A target with several colour attachments clears each to the camera's colour for it.
            for (int attachment = 1; attachment < 4; ++attachment) {
                setClearColor(camera->clearColor(attachment), attachment);
            }
        } else {
            setClearColor(nullptr);
        }

        if (clearDepth) {
            const float clearDepthValue = 1.0f;
            setClearDepth(&clearDepthValue);
        } else {
            setClearDepth(nullptr);
        }

        if (clearStencil) {
            const int clearStencilValue = 0;
            setClearStencil(&clearStencilValue);
        } else {
            setClearStencil(nullptr);
        }
    }

    void RenderPassForward::before()
    {
        if (_beforeCalled) {
            spdlog::error("RenderPassForward parity violation: before() called twice without matching after()");
            assert(!_beforeCalled && "RenderPassForward::before called while pass is already active");
        }
        _beforeCalled = true;
        _executeCalled = false;

        // Linear HDR under a camera frame or Camera::linearOutput (a device flag, not a variant).
        _linearOutput = _hdrPass || (_camera && _camera->camera() && _camera->camera()->linearOutput());
        if (_linearOutput) {
            device()->setHdrPass(true);
        }

#ifndef NDEBUG
        if (!validateRenderActionOrder()) {
            spdlog::error("RenderPassForward parity violation: invalid render action ordering");
            assert(false && "Invalid render action order");
        }
#endif

        updateClears();

        device()->setCurrentViewIndex(_viewIndex);

        if (_firstCameraUse && _firstView && _scene) {
            _scene->fire("prerender", _camera);
        }
        for (const auto* ra : _renderActions) {
            if (ra && ra->firstCameraUse && _firstView && _scene) {
                _scene->fire("prerender", ra->camera);
            }
        }
    }

    void RenderPassForward::prepareShaders()
    {
        if (!_renderer) {
            return;
        }
        for (size_t i = 0; i < _renderActions.size(); ++i) {
            if (i > 0 && _renderActions[i] && _renderActions[i]->clearDepth && _renderActions[i]->layer &&
                _renderActions[i]->layer->clearDepthBuffer()) {
                prepareClearDepthShader(device().get());
            }
        }
        for (const auto* renderAction : _renderActions) {
            if (renderAction && renderAction->camera) {
                _renderer->prepareForwardShaders(renderAction->camera->camera(), renderTarget().get(),
                    renderAction->layer,
                    renderAction->transparent);
            }
        }
    }

    void RenderPassForward::renderRenderAction(RenderAction* renderAction, const bool firstRenderAction)
    {
        if (!_beforeCalled) {
            spdlog::error("RenderPassForward parity violation: renderRenderAction() called before before()");
            assert(_beforeCalled && "Render action executed outside pass lifecycle");
        }
        if (!renderAction || !renderAction->camera || !_renderer) {
            return;
        }

        auto* camera = renderAction->camera->camera();
        auto* layer = renderAction->layer;
        auto* target = renderAction->renderTarget.get();

        if (_scene && _layerEvents) {
            _scene->fire("prerender:layer", renderAction->camera, layer, renderAction->transparent);
        }

        // A later action's LAYER depth clear runs mid-pass (the pass cleared only for the first).
        // DEVIATION: colour and stencil clears are not done mid-pass.
        if (!firstRenderAction && renderAction->clearDepth && layer && layer->clearDepthBuffer()) {
            clearDepthInPass(device().get());
        }

        _renderer->renderForwardLayer(camera, target, layer, renderAction->transparent);

        if (_scene && _layerEvents) {
            _scene->fire("postrender:layer", renderAction->camera, layer, renderAction->transparent);
        }
    }

    void RenderPassForward::execute()
    {
        if (!_beforeCalled) {
            spdlog::error("RenderPassForward parity violation: execute() called before before()");
            assert(_beforeCalled && "RenderPassForward::execute requires before()");
        }
        _executeCalled = true;
        device()->setCurrentViewIndex(_viewIndex);

        for (size_t i = 0; i < _renderActions.size(); ++i) {
            auto* ra = _renderActions[i];
            if (!ra || !_layerComposition || !_layerComposition->isEnabled(ra->layer, ra->transparent)) {
                continue;
            }
            renderRenderAction(ra, i == 0);
        }
    }

    void RenderPassForward::precompile()
    {
        if (!_renderer) {
            return;
        }
        runPrecompileDraws([this] {
            // The HDR state before() would set: the forward variants follow it.
            const bool linearOutput = _hdrPass || (_camera && _camera->camera() && _camera->camera()->linearOutput());
            if (linearOutput) {
                device()->setHdrPass(true);
            }
            for (size_t i = 0; i < _renderActions.size(); ++i) {
                auto* ra = _renderActions[i];
                if (!ra || !ra->camera || !_layerComposition || !_layerComposition->isEnabled(ra->layer, ra->transparent)) {
                    continue;
                }
                if (i > 0 && ra->clearDepth && ra->layer && ra->layer->clearDepthBuffer()) {
                    clearDepthInPass(device().get());
                }
                _renderer->renderForwardLayer(ra->camera->camera(), ra->renderTarget.get(), ra->layer, ra->transparent);
            }
            if (linearOutput) {
                device()->setHdrPass(false);
            }
        });
    }

    void RenderPassForward::after()
    {
        if (!_beforeCalled) {
            spdlog::error("RenderPassForward parity violation: after() called before before()");
            assert(_beforeCalled && "RenderPassForward::after requires before()");
        }
        // A skipped execute is legitimate; only a missed execute() is a violation.
        if (!_executeCalled && !executeSkipped()) {
            spdlog::error("RenderPassForward parity violation: after() called before execute()");
            assert(_executeCalled && "RenderPassForward::after requires execute()");
        }

        device()->setCurrentViewIndex(-1);

        for (const auto* ra : _renderActions) {
            if (ra && ra->lastCameraUse && _lastView && _scene) {
                _scene->fire("postrender", ra->camera);
            }
        }
        if (_lastCameraUse && _lastView && _scene) {
            _scene->fire("postrender", _camera);
        }

        if (_linearOutput) {
            device()->setHdrPass(false);
            _linearOutput = false;
        }

        _beforeCalled = false;
        _executeCalled = false;
    }

    bool RenderPassForward::validateRenderActionOrder() const
    {
        // Each camera's actions must be contiguous, judged within this pass, not from the
        // frame-wide firstCameraUse / lastCameraUse.
        std::unordered_map<const CameraComponent*, bool> activeCameraSpan;

        for (size_t i = 0; i < _renderActions.size(); ++i) {
            const auto* ra = _renderActions[i];
            if (!ra || !ra->camera || !ra->layer) {
                return false;
            }

            const auto* camera = ra->camera;
            const bool firstInBlock = std::none_of(_renderActions.begin(), _renderActions.begin() + static_cast<std::ptrdiff_t>(i),
                [camera](const RenderAction* other) { return other && other->camera == camera; });
            const bool lastInBlock = std::none_of(_renderActions.begin() + static_cast<std::ptrdiff_t>(i) + 1, _renderActions.end(),
                [camera](const RenderAction* other) { return other && other->camera == camera; });
            const bool isActive = activeCameraSpan.contains(camera) && activeCameraSpan.at(camera);

            if (firstInBlock && isActive) {
                return false;
            }
            if (!firstInBlock && !isActive) {
                return false;
            }

            if (firstInBlock) {
                activeCameraSpan[camera] = true;
            }

            if (lastInBlock) {
                if (!activeCameraSpan.contains(camera) || !activeCameraSpan[camera]) {
                    return false;
                }
                activeCameraSpan[camera] = false;
            }
        }

        for (const auto& [camera, active] : activeCameraSpan) {
            (void)camera;
            if (active) {
                return false;
            }
        }
        return true;
    }
}

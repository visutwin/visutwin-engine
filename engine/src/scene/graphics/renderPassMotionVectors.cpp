// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
#include "renderPassMotionVectors.h"

#include <algorithm>

#include "framework/components/camera/cameraComponent.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "renderPassPrepass.h"
#include "scene/camera.h"
#include "scene/graphNode.h"
#include "scene/meshInstance.h"
#include "scene/renderer/motionVectorDraw.h"
#include "scene/renderer/renderer.h"
#include "scene/shader-lib/programLibrary.h"

namespace visutwin::canvas
{
    RenderPassMotionVectors::RenderPassMotionVectors(const std::shared_ptr<GraphicsDevice>& device, Renderer* renderer,
        CameraComponent* cameraComponent)
        : RenderPass(device), _renderer(renderer), _cameraComponent(cameraComponent)
    {
        _name = "RenderPassMotionVectors";
        _requiresCubemaps = false;
    }

    void RenderPassMotionVectors::setFrame(const std::vector<RenderAction*>& actions, LayerComposition* composition,
        Renderer* renderer)
    {
        _actions = actions;
        _composition = composition;
        _renderer = renderer;
    }

    void RenderPassMotionVectors::syncTarget(Texture* sceneDepth)
    {
        const auto gd = device();
        if (!gd || !sceneDepth) {
            return;
        }
        const int width = std::max(static_cast<int>(sceneDepth->width()), 1);
        const int height = std::max(static_cast<int>(sceneDepth->height()), 1);
        if (_target && sceneDepth == _sceneDepth && width == _width && height == _height) {
            return;
        }
        _sceneDepth = sceneDepth;
        _width = width;
        _height = height;

        // Point sampled: a vector blended across a silhouette belongs to neither side.
        if (_texture) {
            _texture->resize(width, height);
        } else {
            TextureOptions options;
            options.name = "CameraFrameMotionVectors";
            options.width = width;
            options.height = height;
            options.format = PixelFormat::PIXELFORMAT_RGBA16F;
            options.mipmaps = false;
            options.minFilter = FilterMode::FILTER_NEAREST;
            options.magFilter = FilterMode::FILTER_NEAREST;
            _texture = std::make_shared<Texture>(gd.get(), options);
            _texture->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
            _texture->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        }

        // A new target each time: one over a depth texture another target resized cannot resize itself.
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = gd.get();
        targetOptions.colorBuffer = _texture.get();
        targetOptions.depthBuffer = sceneDepth;
        targetOptions.depth = true;
        targetOptions.stencil = false;
        targetOptions.samples = 1;
        targetOptions.name = "CameraFrameMotionVectorTarget";
        _target = gd->createRenderTarget(targetOptions);

        init(_target, nullptr);
        // Alpha 0: nothing moved here.
        const Color notMoved(0.0f, 0.0f, 0.0f, 0.0f);
        setClearColor(&notMoved);
        // The scene's depth is tested and kept, never written.
        if (const auto depthOps = depthStencilOps()) {
            depthOps->clearDepth = false;
            depthOps->storeDepth = true;
        }
        setDepthReadOnly(true);
    }

    void RenderPassMotionVectors::execute()
    {
        _drawCount = 0;
        const auto gd = device();
        if (!gd || !_cameraComponent || !_renderer || !_target) {
            return;
        }
        Camera* camera = _cameraComponent->camera();
        if (!camera || !camera->node()) {
            return;
        }
        const GraphicsDevice::DrawDeferralScope deferral(*gd,
            camera->deferUnreadyDraws() ? GraphicsDevice::DrawDeferral::Allowed : GraphicsDevice::DrawDeferral::Forbidden);
        const auto programLibrary = getProgramLibrary(gd);
        if (!programLibrary) {
            return;
        }

        MotionVectorView view;
        view.viewProjection = prepassViewProjection(*gd, *camera, _target.get());
        view.previousClipFromWorld = motionPreviousClipFromWorld(camera->viewProjectionPrevious(), camera->jitters());
        view.frame = gd->renderVersion();
        view.cameraClip = &camera->clipping();
        const Vector3 cameraPosition = camera->node()->position();
        view.lodViewer = &cameraPosition;
        const Vector4 jitter = _renderer->ditherJitterFor(camera);
        view.lodJitter[0] = jitter.getX();
        view.lodJitter[1] = jitter.getY();

        static const auto blendState = std::make_shared<BlendState>();
        static const auto depthState = [] {
            auto state = std::make_shared<DepthState>();
            state->setDepthWrite(false);
            return state;
        }();
        gd->setBlendState(blendState);
        gd->setDepthState(depthState);
        gd->setDepthBias(kDepthBias, kDepthBiasSlope, 0.0f);

        forEachPrepassMeshInstance(*_renderer, *_cameraComponent, _actions, _composition,
            [&](MeshInstance* meshInstance) {
                if (drawMotionVectors(gd.get(), programLibrary.get(), meshInstance, view, camera)) {
                    ++_drawCount;
                }
            });

        gd->setDepthBias(0.0f, 0.0f, 0.0f);
        gd->setMaterial(nullptr);
    }

    void RenderPassMotionVectors::after()
    {
        RenderPass::after();
        if (const auto gd = device(); gd && _cameraComponent && _cameraComponent->camera() && _texture) {
            _cameraComponent->camera()->publishMotionVectorMap(_texture, gd->renderVersion(), _drawCount);
        }
    }
}

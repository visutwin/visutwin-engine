// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
#include "renderPassOcclusionLateDraw.h"

#include "framework/components/camera/cameraComponent.h"
#include "renderer.h"
#include "scene/composition/renderAction.h"

namespace visutwin::canvas
{
    RenderPassOcclusionLateDraw::RenderPassOcclusionLateDraw(const std::shared_ptr<GraphicsDevice>& device,
        LayerComposition* layerComposition, Scene* scene, Renderer* renderer, CameraComponent* camera)
        : RenderPassForward(device, layerComposition, scene, renderer, camera), _lateRenderer(renderer)
    {
        _name = "OcclusionLateDraw";
        setLayerEvents(false);
    }

    void RenderPassOcclusionLateDraw::setActions(const std::vector<RenderAction*>& actions)
    {
        for (const RenderAction* source : actions) {
            if (!source || source->transparent) {
                continue;
            }
            auto action = std::make_unique<RenderAction>(*source);
            action->firstCameraUse = false;
            action->lastCameraUse = false;
            action->clearColor = false;
            action->clearDepth = false;
            action->clearStencil = false;
            addRenderAction(action.get());
            _lateActions.push_back(std::move(action));
        }
    }

    void RenderPassOcclusionLateDraw::execute()
    {
        const CameraComponent* cameraComponent = camera();
        _lateRenderer->setLateOcclusionCamera(cameraComponent ? cameraComponent->camera() : nullptr);
        RenderPassForward::execute();
        _lateRenderer->setLateOcclusionCamera(nullptr);
    }
}

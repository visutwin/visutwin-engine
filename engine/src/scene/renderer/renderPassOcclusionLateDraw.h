// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// The late pass of a two-phase GPU occlusion cull (Camera::gpuOcclusionSecondPhase): a forward
// pass over the camera's opaque actions that draws only the GPU-culled instances the second phase
// revealed, onto the target the camera already rendered (nothing cleared, no camera or layer events).
#pragma once

#include <memory>
#include <vector>

#include "renderPassForward.h"

namespace visutwin::canvas
{
    struct RenderAction;

    class RenderPassOcclusionLateDraw final : public RenderPassForward
    {
    public:
        RenderPassOcclusionLateDraw(const std::shared_ptr<GraphicsDevice>& device, LayerComposition* layerComposition,
            Scene* scene, Renderer* renderer, CameraComponent* camera);

        /// Draws copies of the opaque `actions` into `target` (null: the back buffer). Call after init().
        void setActions(const std::vector<RenderAction*>& actions);

        void execute() override;
        /// Its pipelines are the scene pass's.
        void precompile() override {}

    private:
        Renderer* _lateRenderer;
        std::vector<std::unique_ptr<RenderAction>> _lateActions;
    };
}

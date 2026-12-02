// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.11.2026
//
// The GPU occlusion cull inside a camera frame: after the prepass (which draws every GPU-culled
// instance) it builds the Hi-Z pyramid and culls against THIS frame's depth before the scene
// pass draws. AGENTS.md, GPU occlusion culling.
//
#pragma once

#include <memory>

#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class Camera;
    class Renderer;

    class RenderPassOcclusionCull : public RenderPass
    {
    public:
        RenderPassOcclusionCull(const std::shared_ptr<GraphicsDevice>& device, Renderer* renderer, Camera* camera);

        void prepareShaders() override;
        void execute() override;

    private:
        Renderer* _renderer = nullptr;
        Camera* _camera = nullptr;
    };
}

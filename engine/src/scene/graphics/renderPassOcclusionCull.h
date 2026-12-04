// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.11.2026
//
// The GPU occlusion cull against THIS frame's depth. Inside a camera frame, after the prepass
// (which draws every GPU-culled instance), it builds the Hi-Z pyramid and culls before the scene
// pass draws. Late, for a camera without a frame, after its depth grab, it builds the pyramid and
// runs the second phase of a two-phase cull (Renderer::cullGpuInstancesLate), which a
// RenderPassOcclusionLateDraw then draws. AGENTS.md, GPU occlusion culling.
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
        RenderPassOcclusionCull(const std::shared_ptr<GraphicsDevice>& device, Renderer* renderer, Camera* camera,
            bool late = false);

        void prepareShaders() override;
        void execute() override;

    private:
        Renderer* _renderer = nullptr;
        Camera* _camera = nullptr;
        bool _late = false;
    };
}

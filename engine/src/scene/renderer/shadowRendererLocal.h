// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <scene/frameGraph.h>

#include "shadowCasterFiltering.h"
#include "shadowRenderer.h"
#include "shadowMap.h"
#include "scene/camera.h"
#include "scene/light.h"

namespace visutwin::canvas
{
    class ShadowRendererLocal
    {
    public:
        explicit ShadowRendererLocal(ShadowRenderer* shadowRenderer) : _shadowRenderer(shadowRenderer) {}

        Camera* prepareLights(std::vector<Light*>& shadowLights, const std::vector<Light*>& lights);

        std::vector<Light*>& shadowLights() { return _shadowLights; }

        // A render pass per shadow face of the non-clustered local lights.
        void buildNonClusteredRenderPasses(FrameGraph* frameGraph, const std::vector<Light*>& localLights);

        // Positions local shadow cameras, allocates maps and prepares each face's casters for
        // the lights whose shadow renders this frame.
        void cullLocalLights(const std::vector<Light*>& localLights,
            const std::shared_ptr<GraphicsDevice>& device);

    private:
        ShadowRenderer* _shadowRenderer;

        std::shared_ptr<GraphicsDevice> _device;

        std::vector<Light*> _shadowLights;

        // The scene's casters, shared by every light of the cull; pointers valid this frame only.
        std::vector<ShadowCasterBounds> _casters;
    };
}

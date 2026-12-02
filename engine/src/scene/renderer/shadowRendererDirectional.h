// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2025
//
#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "platform/graphics/renderPass.h"
#include "scene/camera.h"
#include "scene/frameGraph.h"
#include "scene/light.h"

namespace visutwin::canvas
{
    class RenderPassShadowDirectional;
    class Renderer;
    class ShadowRenderer;

    class ShadowRendererDirectional
    {
    public:
        ShadowRendererDirectional(const std::shared_ptr<GraphicsDevice>& device, ShadowRenderer* shadowRenderer);

        // Fits the directional shadow camera to the scene camera's frustum (orthographic,
        // texel-snapped).
        void cull(Light* light, Camera* camera);

        /// Fits a light with shadow bounds: a square map over the bounds as seen from the light,
        /// its depth range reaching to the nearest caster toward the light. One fit for every
        /// camera, under no camera.
        void cullBounds(Light* light);

        std::shared_ptr<RenderPass> getLightRenderPass(Light* light, Camera* camera, int face, bool clearRenderTarget);

        /// `cameraDirShadowLights` keyed by camera; the null camera holds the lights with
        /// shadow bounds, whose one shadow every camera samples.
        void buildNonClusteredRenderPasses(FrameGraph* frameGraph,
            const std::unordered_map<Camera*, std::vector<Light*>>& cameraDirShadowLights);

        // Per-cascade split distances, a linear-logarithmic blend.
        static void generateSplitDistances(Light* light, float nearDist, float farDist);

    private:
        ShadowRenderer* _shadowRenderer = nullptr;
        std::shared_ptr<GraphicsDevice> _device;
    };
}

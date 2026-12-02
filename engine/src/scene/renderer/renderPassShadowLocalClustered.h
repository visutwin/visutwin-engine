// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.10.2025
//
#pragma once

#include <memory>
#include <vector>

#include "shadowRendererLocal.h"
#include "platform/graphics/renderPass.h"
#include "scene/frameGraph.h"
#include "scene/light.h"

namespace visutwin::canvas
{
    /**
     * Renders every clustered local shadow in ONE pass over the LightTextureAtlas. It loads
     * rather than clears (one-shot shadows survive): each face clears its own rect first.
     */
    class RenderPassShadowLocalClustered : public RenderPass
    {
    public:
        RenderPassShadowLocalClustered(const std::shared_ptr<GraphicsDevice>& device,
            ShadowRenderer* shadowRenderer, ShadowRendererLocal* shadowRendererLocal)
            : RenderPass(device), _graphicsDevice(device), _shadowRenderer(shadowRenderer),
              _shadowRendererLocal(shadowRendererLocal) {}

        /// Selects the atlas lights whose shadow renders this frame; disables itself with none.
        void update(const std::vector<Light*>& localLights);

        void execute() override;
        /// The draws of execute(), into a precompile pass.
        void precompile() override;
        void prepareShaders() override;

    private:
        std::shared_ptr<GraphicsDevice> _graphicsDevice;
        ShadowRenderer* _shadowRenderer;
        ShadowRendererLocal* _shadowRendererLocal;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.10.2025
//
#pragma once

#include <array>
#include <memory>
#include <vector>

#include "platform/graphics/renderPass.h"
#include "scene/light.h"

namespace visutwin::canvas
{
    class Camera;
    class LightTextureAtlas;
    class Shader;

    /**
     * Copies each clustered spot and omni cookie into its slot of the cookie atlas: a spot's into
     * the rect its projection maps to, an omni's face by face through the shadow face cameras,
     * so a direction lands on the same texel as in the shadow. Copied when the light got a new
     * slot, the atlas lost its contents, or the cookie's upload version moved.
     *
     * DEVIATION: the copy targets the inset rects and widened faces the sampling uses, not the
     * whole slot at exactly 90 degrees.
     */
    class RenderPassCookieRenderer : public RenderPass
    {
    public:
        RenderPassCookieRenderer(const std::shared_ptr<GraphicsDevice>& device, LightTextureAtlas* atlas);
        ~RenderPassCookieRenderer() override;

        void update(const std::vector<Light*>& lights);

        void execute() override;

    private:
        void filter(const std::vector<Light*>& lights, std::vector<Light*>& filteredLights);
        std::shared_ptr<Shader> blitShader(bool cube);

        LightTextureAtlas* _atlas = nullptr;
        std::vector<Light*> _filteredLights;
        std::shared_ptr<Shader> _shader2D;
        std::shared_ptr<Shader> _shaderCube;
        std::array<std::unique_ptr<Camera>, 6> _faceCameras;
        int _atlasVersion = -1;
        bool _forceCopy = false;
    };
}

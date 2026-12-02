// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
#pragma once

#include <array>
#include <memory>

#include "renderPassShaderQuad.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class Light;
    class RenderTarget;
    class Texture;

    /**
     * Screen-space contact shadows: an RG8 mask, one channel per light, of how much of up to two
     * directional lights reaches each opaque surface, marched through the scene depth
     * (`contact-shadows`). A camera frame runs it between the prepass and the scene pass.
     * AGENTS.md, contact shadows.
     */
    class RenderPassContactShadows final : public RenderPassShaderQuad
    {
    public:
        RenderPassContactShadows(const std::shared_ptr<GraphicsDevice>& device, Texture* sceneDepth,
            CameraComponent* cameraComponent);
        ~RenderPassContactShadows() override;

        /// The scene depth marched and the scene target (its size sizes the jitter). Set again whenever
        /// the frame recreates them.
        void setSceneDepth(Texture* sceneDepth);
        void setSceneTarget(const RenderTarget* target) { _sceneTarget = target; }

        /// Chooses this frame's lights and hands them to the camera; every frame before the passes render.
        void selectLights();

        [[nodiscard]] int lightCount() const;

        [[nodiscard]] Texture* maskTexture() const { return _mask.get(); }

        void prepareShaders() override;
        void execute() override;

        /// ContactShadowUniforms in the program.
        struct Uniforms
        {
            float viewProjection[16];
            float viewProjectionInverse[16];
            float toLight0[4];
            float toLight1[4];
            float params[4];
            float cameraParams[4];
            float size[4];
        };

    private:
        CameraComponent* _cameraComponent = nullptr;
        Texture* _sceneDepth = nullptr;
        const RenderTarget* _sceneTarget = nullptr;
        std::shared_ptr<Texture> _mask;
        std::shared_ptr<RenderTarget> _maskTarget;
        std::array<const Light*, 2> _lights{};
        std::array<std::array<float, 3>, 2> _toLight{};
    };
}

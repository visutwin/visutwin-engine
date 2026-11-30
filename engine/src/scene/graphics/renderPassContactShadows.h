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
     * Screen-space contact shadows: a mask of how much of up to two directional lights reaches
     * each visible opaque surface, found by marching the scene depth from the surface toward
     * the light (the program `contact-shadows`).
     *
     * A camera frame owns it and runs it between its depth prepass and its scene pass, whose
     * opaque draws multiply the lights by the mask (VT_FEATURE_CONTACT_SHADOWS): the frame
     * gives the device the mask (GraphicsDevice::setContactShadowMask) and the pass gives the
     * camera its lights (Camera::setContactShadowLights), by which the renderer names each
     * light's channel. The lights are the first two active, shadow-casting directional lights
     * that light one of the camera's layers; the settings are CameraComponent::contactShadows.
     *
     * The mask is RG8 at the size of the scene depth and persists across frames.
     */
    class RenderPassContactShadows final : public RenderPassShaderQuad
    {
    public:
        RenderPassContactShadows(const std::shared_ptr<GraphicsDevice>& device, Texture* sceneDepth,
            CameraComponent* cameraComponent);
        ~RenderPassContactShadows() override;

        /// The scene depth marched (the prepass's), and the target the scene renders into,
        /// which gives the camera's jitter its size. Again whenever the frame recreates them.
        void setSceneDepth(Texture* sceneDepth);
        void setSceneTarget(const RenderTarget* target) { _sceneTarget = target; }

        /// Chooses this frame's lights and hands them to the camera. Called every frame
        /// before the frame's passes render.
        void selectLights();

        /// How many lights the pass marches this frame (0-2).
        [[nodiscard]] int lightCount() const;

        [[nodiscard]] Texture* maskTexture() const { return _mask.get(); }

        void prepareShaders() override;
        void execute() override;

        /// The uniform block of the program (ContactShadowUniforms).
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

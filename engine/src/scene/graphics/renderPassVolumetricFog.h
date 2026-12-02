// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.07.2026
//
#pragma once

#include <array>
#include <memory>
#include <string>

#include "core/math/matrix4.h"
#include "framework/components/camera/cameraComponent.h"
#include "renderPassShaderQuad.h"

namespace visutwin::canvas
{
    class Light;
    class QuadRender;
    class Scene;
    class Shader;

    /**
     * Ray-marched volumetric fog: in-scattered directional light and transmittance into a
     * reduced-resolution RGBA16F texture, which RenderPassVolumetricFogCombine blends over the
     * scene (CameraComponent::VolumetricFogSettings). Clustered omni and spot lights are added into
     * the same texture after the march, one scissored additive triangle per light.
     * DEVIATION: upstream draws the local lights in a pass of their own over their bounds; a scissor
     * on one target gives the same pixels.
     */
    class RenderPassVolumetricFog : public RenderPassShaderQuad
    {
    public:
        RenderPassVolumetricFog(const std::shared_ptr<GraphicsDevice>& device, Texture* sourceTexture,
            CameraComponent* cameraComponent);
        ~RenderPassVolumetricFog();

        /// rgb in-scattered light, a transmittance.
        Texture* fogTexture() const { return _fogTexture.get(); }

        void setSettings(const VolumetricFogSettings& settings);
        const VolumetricFogSettings& settings() const { return _settings; }

        /// Supplies the directional light and the exposure.
        void setScene(Scene* scene) { _scene = scene; }

        void execute() override;

        void setScale(float value);
        float scale() const { return _scale; }

    private:
        void renderLocalLights(Texture* depthTexture, const Matrix4& cameraWorld, float projScaleX,
            float projScaleY, float exposure, float noiseOffset);

        Texture* _sourceTexture = nullptr;
        CameraComponent* _cameraComponent = nullptr;
        Scene* _scene = nullptr;
        std::shared_ptr<Shader> _localShader;
        std::shared_ptr<QuadRender> _localQuad;

        VolumetricFogSettings _settings;
        float _scale = 0.5f;

        int _frameIndex = 0;
        // The march is the VSM variant.
        bool _marchVsmVariant = false;

        std::shared_ptr<Texture> _fogTexture;
        std::shared_ptr<RenderTarget> _fogRenderTarget;
    };

    /**
     * Depth-aware upsample of the fog texture over the scene: `scene * transmittance + inscatter`.
     */
    class RenderPassVolumetricFogCombine : public RenderPassShaderQuad
    {
    public:
        RenderPassVolumetricFogCombine(const std::shared_ptr<GraphicsDevice>& device,
            CameraComponent* cameraComponent, Texture* fogTexture);

        void setFogTexture(Texture* value) { _fogTexture = value; }

        void execute() override;

    private:
        CameraComponent* _cameraComponent = nullptr;
        Texture* _fogTexture = nullptr;
    };
}

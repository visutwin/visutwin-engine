// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "composeColorSettings.h"
#include "composeEffects.h"
#include "renderPassShaderQuad.h"
#include "composeShaders.h"

namespace visutwin::canvas
{
    class CameraFrameEffect;

    class RenderPassCompose : public RenderPassShaderQuad
    {
    public:
        explicit RenderPassCompose(const std::shared_ptr<GraphicsDevice>& device)
            : RenderPassShaderQuad(device) {}

        Texture* sceneTexture() const { return _sceneTexture; }
        void setSceneTexture(Texture* value) { _sceneTexture = value; }

        /// Source texels per output pixel (the render target scale): the fetch reduces over that
        /// footprint.
        float sceneDownscale() const { return _sceneDownscale; }
        void setSceneDownscale(const float value) { _sceneDownscale = value; }

        Texture* bloomTexture() const { return _bloomTexture; }
        void setBloomTexture(Texture* value) { _bloomTexture = value; }

        Texture* cocTexture() const { return _cocTexture; }
        void setCocTexture(Texture* value) { _cocTexture = value; }

        Texture* blurTexture() const { return _blurTexture; }
        void setBlurTexture(Texture* value) { _blurTexture = value; }

        Texture* ssaoTexture() const { return _ssaoTexture; }
        void setSsaoTexture(Texture* value) { _ssaoTexture = value; }

        bool taaEnabled() const { return _taaEnabled; }
        void setTaaEnabled(const bool value) { _taaEnabled = value; }

        bool blurTextureUpscale() const { return _blurTextureUpscale; }
        void setBlurTextureUpscale(const bool value) { _blurTextureUpscale = value; }

        float bloomIntensity() const { return _bloomIntensity; }
        void setBloomIntensity(const float value) { _bloomIntensity = value; }

        bool dofEnabled() const { return _dofEnabled; }
        void setDofEnabled(const bool value) { _dofEnabled = value; }

        float dofIntensity() const { return _dofIntensity; }
        void setDofIntensity(const float value) { _dofIntensity = value; }

        float sharpness() const { return _sharpness; }
        void setSharpness(const float value) { _sharpness = value; }

        int toneMapping() const { return _toneMapping; }
        void setToneMapping(const int value) { _toneMapping = value; }

        float exposure() const { return _exposure; }
        void setExposure(const float value) { _exposure = value; }

        // Single-pass DOF
        Texture* depthTexture() const { return _depthTexture; }
        void setDepthTexture(Texture* value) { _depthTexture = value; }

        float dofFocusDistance() const { return _dofFocusDistance; }
        void setDofFocusDistance(const float value) { _dofFocusDistance = value; }

        float dofFocusRange() const { return _dofFocusRange; }
        void setDofFocusRange(const float value) { _dofFocusRange = value; }

        float dofBlurRadius() const { return _dofBlurRadius; }
        void setDofBlurRadius(const float value) { _dofBlurRadius = value; }

        float dofCameraNear() const { return _dofCameraNear; }
        void setDofCameraNear(const float value) { _dofCameraNear = value; }

        float dofCameraFar() const { return _dofCameraFar; }
        void setDofCameraFar(const float value) { _dofCameraFar = value; }

        /// In the camera's units (fringing is converted when packed).
        const ComposeColorSettings& colorSettings() const { return _color; }
        void setColorSettings(const ComposeColorSettings& value) { _color = value; }

        /// Those active with a compose slot are composed each time the shader is prepared, so an
        /// effect's update() after this call is what the frame composes.
        void setEffects(const std::vector<std::shared_ptr<CameraFrameEffect>>& effects) { _effects = effects; }
        const ComposeEffectsBuild& effectsBuild() const { return _effectsBuild; }

        /// The debug view shown instead of the composition (composeDebugMode); empty for none.
        const std::string& debugView() const { return _debugView; }
        void setDebugView(const std::string& value) { _debugView = value; }

        /// For getLinearScreenDepth; its clip planes are the DOF camera planes.
        void setCameraOrthographic(const bool value) { _cameraOrthographic = value; }

        void execute() override;
        void prepareShaders() override;

    private:
        compose_shaders::ComposeUniforms packUniforms() const;
        /// The shader for these switches (compose_shaders::composeSwitches) and the effects.
        void selectShader(uint32_t switches);

        Texture* _sceneTexture = nullptr;
        float _sceneDownscale = 1.0f;
        Texture* _bloomTexture = nullptr;
        Texture* _cocTexture = nullptr;
        Texture* _blurTexture = nullptr;
        Texture* _ssaoTexture = nullptr;
        bool _taaEnabled = false;
        bool _blurTextureUpscale = false;
        float _bloomIntensity = 0.01f;
        bool _dofEnabled = false;
        float _dofIntensity = 1.0f;
        float _sharpness = 0.0f;
        int _toneMapping = 0;
        float _exposure = 1.0f;

        Texture* _depthTexture = nullptr;
        float _dofFocusDistance = 1.0f;
        float _dofFocusRange = 0.5f;
        float _dofBlurRadius = 3.0f;
        float _dofCameraNear = 0.01f;
        float _dofCameraFar = 100.0f;

        ComposeColorSettings _color;

        std::vector<std::shared_ptr<CameraFrameEffect>> _effects;
        ComposeEffectsBuild _effectsBuild;
        std::string _reportedErrors;
        uint32_t _shaderSwitches = 0u;   // the switches the current shader was specialised for
        std::string _debugView;
        bool _cameraOrthographic = false;
    };
}

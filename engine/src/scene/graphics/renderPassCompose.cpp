// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// The post chain in one quad: the Slang program compose.slang, its block in composeShaders.h.
//
#include "renderPassCompose.h"

#include <spdlog/spdlog.h>

#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/shader.h"
#include "platform/graphics/texture.h"
#include "scene/graphics/cameraFrameEffect.h"
#include "scene/graphics/composeShaders.h"
#include "scene/shader-lib/slangShaders.h"

namespace visutwin::canvas
{
    void RenderPassCompose::prepareShaders()
    {
        // Built every time (an effect's defines and uniform names can change per frame); the shader is
        // cached by the generated text, so an unchanged composition costs a lookup.
        _effectsBuild = buildComposeEffects(_effects, _debugView);
        std::string errors;
        for (const auto& error : _effectsBuild.errors) {
            errors += error + "\n";
        }
        if (errors != _reportedErrors) {
            _reportedErrors = errors;
            for (const auto& error : _effectsBuild.errors) {
                spdlog::error("RenderPassCompose: {}", error);
            }
        }

        selectShader(compose_shaders::composeSwitches(packUniforms()));
    }

    void RenderPassCompose::selectShader(const uint32_t switches)
    {
        const auto gd = device();
        if (!gd) {
            return;
        }
        _shaderSwitches = switches;
        // The switches are feature word 0: every combination specialises the one library.
        ShaderFeatureSet features;
        features.setWord(0, switches);
        if (_effectsBuild.source.empty()) {
            useSlangShader("compose", {}, features);
            return;
        }
        auto composed = getOrCreateSlangShaderWithFiles(gd.get(), "compose",
            {{"compose-effects.slang", _effectsBuild.source}}, {}, features);
        // A chunk that fails to compile drops the effects rather than blacking out the frame.
        if (composed) {
            setShader(composed);
        } else {
            useSlangShader("compose", {}, features);
        }
    }

    void RenderPassCompose::execute()
    {
        const auto gd = device();
        if (!gd) {
            return;
        }

        // Normally prepared already; a setting changed since by a pass of this frame re-specialises.
        if (!shader()) {
            prepareShaders();
        }
        const compose_shaders::ComposeUniforms uniforms = packUniforms();
        if (const uint32_t switches = compose_shaders::composeSwitches(uniforms); switches != _shaderSwitches) {
            selectShader(switches);
        }
        if (!shader()) {
            return;
        }

        setQuadTextureBinding(0, _sceneTexture);
        setQuadTextureBinding(1, _bloomTexture);
        setQuadTextureBinding(2, _ssaoTexture);
        setQuadTextureBinding(3, _depthTexture);
        setQuadTextureBinding(4, _color.colorLUT);
        setQuadTextureBinding(5, _color.colorLUT2);
        setQuadTextureBinding(6, _cocTexture);
        setQuadTextureBinding(7, _blurTexture);
        for (size_t input = kComposeFirstEffectInput; input < kQuadTextureInputs; ++input) {
            setQuadTextureBinding(input, nullptr);
        }
        for (const auto& placement : _effectsBuild.texturePlacements) {
            const auto& textures = placement.effect->textureUniforms();
            if (placement.uniform < textures.size()) {
                setQuadTextureBinding(static_cast<size_t>(placement.input), textures[placement.uniform].second);
            }
        }
        setQuadUniforms(uniforms);
        RenderPassShaderQuad::execute();
    }

    compose_shaders::ComposeUniforms RenderPassCompose::packUniforms() const
    {
        compose_shaders::ComposeUniforms uniforms{};
        uniforms.dofEnabled = _dofEnabled ? 1u : 0u;
        uniforms.taaEnabled = _taaEnabled ? 1u : 0u;
        uniforms.ssaoEnabled = _ssaoTexture ? 1u : 0u;
        uniforms.bloomEnabled = _bloomTexture ? 1u : 0u;
        uniforms.blurTextureUpscale = _blurTextureUpscale ? 1u : 0u;
        uniforms.bloomIntensity = _bloomIntensity;
        uniforms.dofIntensity = _dofIntensity;
        // The CAS weight must be NEGATIVE to sharpen (a positive one blurs); 0 keeps the stage off.
        uniforms.sharpness = _sharpness > 0.0f ? (-0.125f - 0.075f * _sharpness) : 0.0f;
        uniforms.tonemapMode = static_cast<uint32_t>(_toneMapping);
        uniforms.exposure = _exposure;
        if (_sceneTexture && _sceneTexture->width() > 0 && _sceneTexture->height() > 0) {
            uniforms.sceneTextureInvRes[0] = 1.0f / static_cast<float>(_sceneTexture->width());
            uniforms.sceneTextureInvRes[1] = 1.0f / static_cast<float>(_sceneTexture->height());
        }
        uniforms.sceneDownscale = _sceneDownscale;

        // Single-pass DOF (from the scene depth buffer).
        uniforms.dofFocusDistance = _dofFocusDistance;
        uniforms.dofFocusRange = _dofFocusRange;
        uniforms.dofBlurRadius = _dofBlurRadius;
        uniforms.dofCameraNear = _dofCameraNear;
        uniforms.dofCameraFar = _dofCameraFar;
        uniforms.cameraOrthographic = _cameraOrthographic ? 1u : 0u;

        // The effects' uniforms, and the debug view (the depth view needs a depth).
        packComposeEffectData(_effectsBuild, uniforms.effectData);
        uniforms.debugMode = composeDebugMode(_debugView, _effectsBuild);
        if (uniforms.debugMode == compose_shaders::kComposeDebugDepth && !_depthTexture) {
            uniforms.debugMode = compose_shaders::kComposeDebugMissing;
        }

        const ComposeColorSettings& c = _color;
        uniforms.vignetteEnabled = c.vignetteEnabled ? 1u : 0u;
        uniforms.vignetteInner = c.vignetteInner;
        uniforms.vignetteOuter = c.vignetteOuter;
        uniforms.vignetteCurvature = c.vignetteCurvature;
        uniforms.vignetteIntensity = c.vignetteIntensity;
        uniforms.vignetteColorR = c.vignetteColor[0];
        uniforms.vignetteColorG = c.vignetteColor[1];
        uniforms.vignetteColorB = c.vignetteColor[2];

        uniforms.fringingIntensity = c.fringingIntensity / 1024.0f;

        uniforms.gradingEnabled = c.gradingEnabled ? 1u : 0u;
        uniforms.gradingBrightness = c.gradingBrightness;
        uniforms.gradingContrast = c.gradingContrast;
        uniforms.gradingSaturation = c.gradingSaturation;
        // The tint scales each output channel, so it folds into the mixer rows.
        for (int i = 0; i < 3; ++i) {
            uniforms.gradingMixerRed[i] = c.gradingMixerRed[i] * c.gradingTint[0];
            uniforms.gradingMixerGreen[i] = c.gradingMixerGreen[i] * c.gradingTint[1];
            uniforms.gradingMixerBlue[i] = c.gradingMixerBlue[i] * c.gradingTint[2];
        }

        uniforms.colorEnhanceEnabled =
            (c.colorEnhanceShadows != 0.0f || c.colorEnhanceHighlights != 0.0f ||
             c.colorEnhanceVibrance != 0.0f || c.colorEnhanceDehaze != 0.0f ||
             c.colorEnhanceMidtones != 0.0f) ? 1u : 0u;
        uniforms.ceShadows = c.colorEnhanceShadows;
        uniforms.ceHighlights = c.colorEnhanceHighlights;
        uniforms.ceVibrance = c.colorEnhanceVibrance;
        uniforms.ceDehaze = c.colorEnhanceDehaze;
        uniforms.ceMidtones = c.colorEnhanceMidtones;

        uniforms.lutEnabled = c.colorLUT ? 1u : 0u;
        uniforms.lut2Enabled = c.colorLUT2 ? 1u : 0u;
        uniforms.lutIntensity1 = c.colorLUTIntensity;
        uniforms.lutIntensity2 = c.colorLUTIntensity2;
        uniforms.lutBlend = c.colorLUTBlend;

        // Slots match compose.slang. With 6 (CoC) and 7 (blur) both bound the multi-pass DOF replaces
        // the single-pass blur.
        const bool multipassDof = _cocTexture != nullptr && _blurTexture != nullptr;
        uniforms.dofMultipass = multipassDof ? 1u : 0u;
        if (multipassDof && _blurTexture->width() > 0 && _blurTexture->height() > 0) {
            uniforms.dofBlurTexelX = 1.0f / static_cast<float>(_blurTexture->width());
            uniforms.dofBlurTexelY = 1.0f / static_cast<float>(_blurTexture->height());
        }
        return uniforms;
    }
}

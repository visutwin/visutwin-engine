// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#include "renderPassSsao.h"

#include <cmath>
#include <random>

#include "renderPassDepthAwareBlur.h"
#include "scene/graphics/colorTarget.h"
#include "core/math/color.h"
#include "core/math/defines.h"
#include "framework/components/camera/cameraComponent.h"
#include "platform/graphics/graphicsDevice.h"
#include "scene/graphics/ssaoShaders.h"
#include "platform/graphics/shader.h"
#include "scene/camera.h"

namespace visutwin::canvas
{
    namespace
    {
        struct SsaoPassParams
        {
            Texture* depthTexture = nullptr;
            float positionParamsX = 1.0f;
            float positionParamsY = 1.0f;
            float orthographic = 0.0f;
            float invResolutionX = 0.0f;
            float invResolutionY = 0.0f;
            int sampleCount = 12;
            float spiralTurns = 10.0f;
            float angleIncCos = 0.0f;
            float angleIncSin = 0.0f;
            float invRadiusSquared = 0.0f;
            float minHorizonAngleSineSquared = 0.0f;
            float bias = 0.001f;
            float peak2 = 0.0f;
            float intensity = 0.0f;
            float power = 6.0f;
            float projectionScaleRadius = 0.0f;
            float randomize = 0.0f;
            float cameraNear = 0.1f;
            float cameraFar = 1000.0f;
        };
    }


    RenderPassSsao::RenderPassSsao(const std::shared_ptr<GraphicsDevice>& device, Texture* sourceTexture,
        CameraComponent* cameraComponent, const bool blurEnabled)
        : RenderPassShaderQuad(device), _sourceTexture(sourceTexture),
          _cameraComponent(cameraComponent)
    {
        // R8 occlusion; RenderTarget stores a raw pointer, so _ssaoTexture keeps the texture alive.
        _ssaoRenderTarget = createSsaoRenderTarget("SsaoFinalTexture", _ssaoTexture);

        auto options = std::make_shared<RenderPassOptions>();
        options->resizeSource = std::shared_ptr<Texture>(_sourceTexture, [](Texture*) {});
        init(_ssaoRenderTarget, options);

        // Cleared to white (no occlusion) to avoid a load.
        const Color clearWhite(1.0f, 1.0f, 1.0f, 1.0f);
        setClearColor(&clearWhite);

        // Optional bilateral blur passes
        if (blurEnabled) {
            _blurTempRenderTarget = createSsaoRenderTarget("SsaoTempTexture", _blurTempTexture);

            // Horizontal blur: reads from SSAO RT → writes to temp RT
            _blurPassH = std::make_shared<RenderPassDepthAwareBlur>(
                device, _ssaoTexture.get(), _cameraComponent, true);
            auto blurHOptions = std::make_shared<RenderPassOptions>();
            blurHOptions->resizeSource = _ssaoTexture;
            _blurPassH->init(_blurTempRenderTarget, blurHOptions);
            const Color clearBlack(0.0f, 0.0f, 0.0f, 0.0f);
            _blurPassH->setClearColor(&clearBlack);
            addAfterPass(_blurPassH);

            // Vertical blur: reads from temp RT → writes back to SSAO RT
            _blurPassV = std::make_shared<RenderPassDepthAwareBlur>(
                device, _blurTempTexture.get(), _cameraComponent, false);
            auto blurVOptions = std::make_shared<RenderPassOptions>();
            blurVOptions->resizeSource = _ssaoTexture;
            _blurPassV->init(_ssaoRenderTarget, blurVOptions);
            _blurPassV->setClearColor(&clearBlack);
            addAfterPass(_blurPassV);
        }
    }

    RenderPassSsao::~RenderPassSsao() = default;

    std::shared_ptr<RenderTarget> RenderPassSsao::createSsaoRenderTarget(const std::string& name,
        std::shared_ptr<Texture>& outTexture) const
    {
        auto [texture, target] = createColorTarget(device().get(), name, PixelFormat::PIXELFORMAT_R8);
        outTexture = std::move(texture);
        return target;
    }

    void RenderPassSsao::prepareShaders()
    {
        if (!shader()) {
            useSlangShader("ssao");
        }
    }

    void RenderPassSsao::execute()
    {
        const auto gd = device();
        if (!gd || !_cameraComponent || !_cameraComponent->camera()) {
            return;
        }

        Texture* depthTexture = gd->sceneDepthMap();
        if (!depthTexture) {
            return;
        }

        const auto* camera = _cameraComponent->camera();
        const auto rt = renderTarget();
        if (!rt || !rt->colorBuffer()) {
            return;
        }

        const auto width = static_cast<float>(rt->colorBuffer()->width());
        const auto height = static_cast<float>(rt->colorBuffer()->height());

        if (width <= 0.0f || height <= 0.0f) {
            return;
        }

        // The view-space extent of the screen: per unit of depth under a perspective projection,
        // in total under an orthographic one.
        const Matrix4& projection = _cameraComponent->projectionMatrix();
        const float projectionX = std::abs(projection.getElement(0, 0));
        const float projectionY = std::abs(projection.getElement(1, 1));
        if (projectionX <= 0.0f || projectionY <= 0.0f) {
            return;
        }
        const bool orthographic = camera->projection() == ProjectionType::Orthographic;
        const float spiralTurns = 10.0f;
        const float step = (1.0f / (static_cast<float>(_sampleCount) - 0.5f)) * spiralTurns * 2.0f * PI;

        // World-space radius: independent of the render target scale.
        const float worldRadius = _radius;

        const float bias = 0.001f;
        const float peak = 0.1f * worldRadius;
        const float computedIntensity = 2.0f * (peak * 2.0f * PI) * _intensity / static_cast<float>(_sampleCount);

        // Pixels per world unit at unit depth (at any depth, orthographic), from the actual
        // (possibly scaled) target height: the disk covers the world radius at any field of view
        // and scale. The shader converts it to UV through invResolution of the same target.
        const float projectionScale = 0.5f * height * projectionY;

        const float minAngleSin = std::sin(_minAngle * DEG_TO_RAD);

        // Randomized noise (a simple PRNG).
        if (_randomize) {
            _blueNoiseValue = static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX);
        } else {
            _blueNoiseValue = 0.0f;
        }

        SsaoPassParams params;
        params.depthTexture = depthTexture;
        params.positionParamsX = 2.0f / projectionX;
        params.positionParamsY = 2.0f / projectionY;
        params.orthographic = orthographic ? 1.0f : 0.0f;
        params.invResolutionX = 1.0f / width;
        params.invResolutionY = 1.0f / height;
        params.sampleCount = _sampleCount;
        params.spiralTurns = spiralTurns;
        params.angleIncCos = std::cos(step);
        params.angleIncSin = std::sin(step);
        params.invRadiusSquared = 1.0f / (worldRadius * worldRadius);
        params.minHorizonAngleSineSquared = minAngleSin * minAngleSin;
        params.bias = bias;
        params.peak2 = peak * peak;
        params.intensity = computedIntensity;
        params.power = _power;
        params.projectionScaleRadius = projectionScale * worldRadius;
        params.randomize = _blueNoiseValue;
        params.cameraNear = camera->nearClip();
        params.cameraFar = camera->farClip();

        // Normally prepared already by the frame graph.
        prepareShaders();
        if (!shader()) {
            return;
        }

        ssao_shaders::SsaoUniforms uniforms{};
        uniforms.positionParams[0] = params.positionParamsX;
        uniforms.positionParams[1] = params.positionParamsY;
        uniforms.orthographic = params.orthographic;
        uniforms.invResolution[0] = params.invResolutionX;
        uniforms.invResolution[1] = params.invResolutionY;
        uniforms.sampleCount[0] = static_cast<float>(params.sampleCount);
        uniforms.sampleCount[1] = 1.0f / static_cast<float>(params.sampleCount);
        uniforms.spiralTurns = params.spiralTurns;
        uniforms.angleIncCosSin[0] = params.angleIncCos;
        uniforms.angleIncCosSin[1] = params.angleIncSin;
        uniforms.maxLevel = 0.0f;
        uniforms.invRadiusSquared = params.invRadiusSquared;
        uniforms.minHorizonAngleSineSquared = params.minHorizonAngleSineSquared;
        uniforms.bias = params.bias;
        uniforms.peak2 = params.peak2;
        uniforms.intensity = params.intensity;
        uniforms.power = params.power;
        uniforms.projectionScaleRadius = params.projectionScaleRadius;
        uniforms.randomize = params.randomize;
        uniforms.cameraNear = params.cameraNear;
        uniforms.cameraFar = params.cameraFar;

        setQuadTextureBinding(0, params.depthTexture);
        setQuadUniforms(uniforms);
        RenderPassShaderQuad::execute();
    }

    void RenderPassSsao::after()
    {
    }

    void RenderPassSsao::setScale(const float value)
    {
        _scale = value;
        auto options = std::make_shared<RenderPassOptions>();
        options->resizeSource = std::shared_ptr<Texture>(_sourceTexture, [](Texture*) {});
        options->scaleX = value;
        options->scaleY = value;
        setOptions(options);
    }
}

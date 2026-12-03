// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
#include "renderPassContactShadows.h"

#include <algorithm>

#include "colorTarget.h"
#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/componentRegistry.h"
#include "framework/components/light/lightComponent.h"
#include "framework/entity.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "renderPassPrepass.h"
#include "scene/camera.h"

namespace visutwin::canvas
{
    RenderPassContactShadows::RenderPassContactShadows(const std::shared_ptr<GraphicsDevice>& device,
        Texture* sceneDepth, CameraComponent* cameraComponent)
        : RenderPassShaderQuad(device), _cameraComponent(cameraComponent)
    {
        _name = "RenderPassContactShadows";
        const int width = sceneDepth ? std::max(static_cast<int>(sceneDepth->width()), 1) : 4;
        const int height = sceneDepth ? std::max(static_cast<int>(sceneDepth->height()), 1) : 4;
        auto mask = createColorTarget(device.get(), "ContactShadowMask", PixelFormat::PIXELFORMAT_RG8, width, height);
        _mask = mask.texture;
        _maskTarget = mask.target;
        setSceneDepth(sceneDepth);
    }

    RenderPassContactShadows::~RenderPassContactShadows()
    {
        // The camera keeps its lights by address and the device the mask by lane: neither may outlive
        // the pass.
        if (_cameraComponent && _cameraComponent->camera()) {
            _cameraComponent->camera()->setContactShadowLights({});
        }
        if (const auto gd = device(); gd && gd->contactShadowMask() == _mask.get()) {
            gd->setContactShadowMask(nullptr);
        }
    }

    void RenderPassContactShadows::setSceneDepth(Texture* sceneDepth)
    {
        _sceneDepth = sceneDepth;
        auto options = std::make_shared<RenderPassOptions>();
        if (sceneDepth) {
            options->resizeSource = std::shared_ptr<Texture>(sceneDepth, [](Texture*) {});
        }
        init(_maskTarget, options);
    }

    void RenderPassContactShadows::selectLights()
    {
        _lights = {};
        Camera* camera = _cameraComponent ? _cameraComponent->camera() : nullptr;
        if (!camera) {
            return;
        }
        int count = 0;
        for (auto* component : instancesOf<LightComponent>(_cameraComponent->registry())) {
            if (count == 2) {
                break;
            }
            if (!component || !component->active() || !component->entity() || !component->light() ||
                component->type() != LightType::LIGHTTYPE_DIRECTIONAL || !component->castShadows()) {
                continue;
            }
            const auto& layers = _cameraComponent->layers();
            if (!std::any_of(layers.begin(), layers.end(),
                    [component](const int layer) { return component->rendersLayer(layer); })) {
                continue;
            }
            const Vector3 toLight = component->direction() * -1.0f;
            _lights[count] = component->light();
            _toLight[count] = {toLight.getX(), toLight.getY(), toLight.getZ()};
            ++count;
        }
        camera->setContactShadowLights(_lights);
    }

    int RenderPassContactShadows::lightCount() const
    {
        return (_lights[0] ? 1 : 0) + (_lights[1] ? 1 : 0);
    }

    void RenderPassContactShadows::prepareShaders()
    {
        if (!shader()) {
            useSlangShader("contact-shadows");
        }
    }

    void RenderPassContactShadows::execute()
    {
        prepareShaders();
        const auto gd = device();
        Camera* camera = _cameraComponent ? _cameraComponent->camera() : nullptr;
        if (!gd || !shader() || !camera || !_sceneDepth) {
            return;
        }
        // The opaque draws of this camera's scene passes read the mask from here on.
        gd->setContactShadowMask(_mask.get());
        if (lightCount() == 0 && !gd->precompilePass()) {
            return;
        }

        const auto& settings = _cameraComponent->contactShadows();
        Uniforms uniforms{};
        // The prepass's matrix: the camera's own are stored only when its forward pass runs, later.
        const Matrix4 viewProjection = prepassViewProjection(*gd, *camera, _sceneTarget);
        viewProjection.store(uniforms.viewProjection);
        viewProjection.inverse().store(uniforms.viewProjectionInverse);
        for (int i = 0; i < 2; ++i) {
            float* toLight = i == 0 ? uniforms.toLight0 : uniforms.toLight1;
            toLight[0] = _toLight[i][0];
            toLight[1] = _toLight[i][1];
            toLight[2] = _toLight[i][2];
            toLight[3] = _lights[i] ? 1.0f : 0.0f;
        }
        const float length = std::max(settings.length, 0.0f);
        const int steps = std::clamp(settings.steps, 4, 64);
        uniforms.params[0] = length;
        // Never thinner than one step: a thinner window is jumped over and the mask stays lit.
        uniforms.params[1] = std::max({settings.thickness, length / static_cast<float>(steps), 1e-4f});
        uniforms.params[2] = static_cast<float>(steps);
        uniforms.params[3] = std::clamp(settings.intensity, 0.0f, 1.0f);
        uniforms.cameraParams[0] = camera->nearClip();
        uniforms.cameraParams[1] = camera->farClip();
        uniforms.cameraParams[2] = camera->projection() == ProjectionType::Orthographic ? 1.0f : 0.0f;
        // Under a jittered camera something accumulates the frames, so the noise moves.
        uniforms.cameraParams[3] = camera->jitter() > 0.0f
            ? static_cast<float>(gd->renderVersion() % 64) * 5.588238f : 0.0f;
        const float width = static_cast<float>(std::max<uint32_t>(_sceneDepth->width(), 1u));
        const float height = static_cast<float>(std::max<uint32_t>(_sceneDepth->height(), 1u));
        uniforms.size[0] = width;
        uniforms.size[1] = height;
        uniforms.size[2] = 1.0f / width;
        uniforms.size[3] = 1.0f / height;

        setQuadTextureBinding(0, _sceneDepth);
        setQuadUniforms(uniforms);
        RenderPassShaderQuad::execute();
    }
}

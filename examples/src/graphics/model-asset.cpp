// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream graphics/model-asset.
//
// The marble statue turning, beside a small still clone of it.
//
// DEVIATION: the engine has no legacy model component, so the container's render entity
// hierarchy is instantiated instead; the two draw the same.
//
#include <memory>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "framework/handlers/containerResource.h"
#include "scene/constants.h"

using namespace visutwin::canvas;

class ModelAssetExample final: public ExampleApp
{
public:
    ModelAssetExample(): ExampleApp({}) {}

protected:
    bool create() override
    {
        _statueAsset = std::make_unique<Asset>("statue", AssetType::CONTAINER, assetPath("models/statue.glb"));
        auto* statue = _statueAsset->resourceAs<ContainerResource>();
        if (!statue) {
            spdlog::error("Failed to load models/statue.glb");
            return false;
        }

        scene()->setAmbientLight(0.2f, 0.2f, 0.2f);

        _entity = statue->instantiateRenderEntity();
        _entity->setEngine(engine());
        for (auto* render : _entity->findComponents<RenderComponent>()) {
            render->setCastShadows(true);
        }
        root()->addChild(_entity);

        Entity* clone = _entity->clone();
        clone->setLocalScale(0.2f, 0.2f, 0.2f);
        clone->setLocalPosition(-4.0f, 12.0f, 0.0f);
        root()->addChild(clone);

        auto* camera = createCamera(Vector3(0.0f, 7.0f, 24.0f));
        auto* cameraComponent = camera->findComponent<CameraComponent>();
        if (!cameraComponent || !cameraComponent->camera()) {
            spdlog::error("Failed to create the camera");
            return false;
        }
        cameraComponent->camera()->setClearColor(Color(0.4f, 0.45f, 0.5f, 1.0f));

        auto* light = new Entity();
        light->setEngine(engine());
        if (auto* lightComponent = static_cast<LightComponent*>(light->addComponent<LightComponent>())) {
            lightComponent->setType(LightType::LIGHTTYPE_OMNI);
            lightComponent->setColor(Color(1.0f, 1.0f, 1.0f, 1.0f));
            lightComponent->setRange(100.0f);
            lightComponent->setCastShadows(true);
        }
        light->setLocalPosition(5.0f, 0.0f, 15.0f);
        root()->addChild(light);

        return true;
    }

    void update(const float dt) override
    {
        if (_entity) {
            _entity->rotate(0.0f, 10.0f * dt, 0.0f);
        }
    }

private:
    std::unique_ptr<Asset> _statueAsset;
    Entity* _entity = nullptr;
};

VISUTWIN_EXAMPLE_MAIN(ModelAssetExample)

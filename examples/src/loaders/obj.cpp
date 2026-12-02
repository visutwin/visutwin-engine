// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.10.2026
//
// Port of upstream loaders/obj.
//
// monkey.obj, three Suzanne heads, each given a random diffuse colour, spinning about Y.
//
// DEVIATION: the colours come from a fixed seed, so every run draws the same ones.
//
// DEVIATION: the engine's OBJ parser starts a mesh instance per `o` object, where upstream's
// sample parser starts one at every `o`, `g` and `usemtl`; for this file both give three. The
// missing monkey.mtl only makes the parser warn and fall back to its default material.
//
#include <memory>
#include <random>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

namespace
{
    constexpr const char* kModel = "models/monkey.obj";

    // Degrees per second about the world Y axis.
    constexpr float kSpinSpeed = 100.0f;
}

class ObjLoaderExample final: public ExampleApp
{
public:
    ObjLoaderExample(): ExampleApp({}) {}

protected:
    bool create() override
    {
        scene()->setAmbientLight(0.2f, 0.2f, 0.2f);

        _asset = std::make_unique<Asset>("monkey", AssetType::CONTAINER, assetPath(kModel));
        ContainerResource* container = _asset->resourceAs<ContainerResource>();
        if (!container) {
            spdlog::error("Failed to load {}", kModel);
            return false;
        }

        _model = container->instantiateRenderEntity();
        if (!_model) {
            spdlog::error("Failed to instantiate {}", kModel);
            return false;
        }
        _model->setEngine(engine());
        root()->addChild(_model);

        // Add a randomly generated material to all mesh instances.
        std::mt19937 rng(1u);
        std::uniform_real_distribution<float> random01(0.0f, 1.0f);
        int meshInstanceCount = 0;
        for (auto* render : _model->findComponents<RenderComponent>()) {
            for (auto* meshInstance : render->meshInstances()) {
                auto material = std::make_shared<StandardMaterial>();
                const float r = random01(rng);
                const float g = random01(rng);
                const float b = random01(rng);
                material->setDiffuse(Color(r, g, b));
                meshInstance->setMaterial(material);
                ++meshInstanceCount;
            }
        }

        auto* camera = createCamera(Vector3(0.0f, 0.0f, 5.0f));
        if (auto* cameraComponent = camera->findComponent<CameraComponent>()) {
            cameraComponent->camera()->setClearColor(Color(0.4f, 0.45f, 0.5f, 1.0f));
        }

        auto* light = new Entity();
        light->setEngine(engine());
        if (auto* lc = static_cast<LightComponent*>(light->addComponent<LightComponent>())) {
            lc->setType(LightType::LIGHTTYPE_OMNI);
            lc->setColor(Color(1.0f, 1.0f, 1.0f));
            lc->setRange(100.0f);
        }
        light->setLocalPosition(5.0f, 0.0f, 15.0f);
        root()->addChild(light);

        spdlog::info("OBJ: {} mesh instances", meshInstanceCount);
        return true;
    }

    void update(const float dt) override
    {
        _model->rotate(0.0f, kSpinSpeed * dt, 0.0f);
    }

private:
    std::unique_ptr<Asset> _asset;
    Entity* _model = nullptr;
};

VISUTWIN_EXAMPLE_MAIN(ObjLoaderExample)

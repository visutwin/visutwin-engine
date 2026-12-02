// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Port of upstream loaders/glb.
//
// A cube on a plane with two cameras and two punctual lights from the glb; the active camera
// switches every two seconds.
//
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "scene/camera.h"

using namespace visutwin::canvas;

namespace
{
    constexpr const char* kModel = "models/geometry-camera-light.glb";

    // Physical camera settings for the glb's cameras.
    constexpr float kAperture = 4.0f;
    constexpr float kShutter = 1.0f / 100.0f;
    constexpr float kSensitivity = 500.0f;

    constexpr float kSwitchInterval = 2.0f;
}

class GlbLoaderExample final: public ExampleApp
{
public:
    GlbLoaderExample(): ExampleApp({}) {}

protected:
    bool create() override
    {
        _asset = std::make_unique<Asset>("scene", AssetType::CONTAINER, assetPath(kModel));
        ContainerResource* container = _asset->resourceAs<ContainerResource>();
        if (!container) {
            spdlog::error("Failed to load {}", kModel);
            return false;
        }

        Entity* entity = container->instantiateRenderEntity();
        if (!entity) {
            spdlog::error("Failed to instantiate {}", kModel);
            return false;
        }
        entity->setEngine(engine());
        root()->addChild(entity);

// glb lights use physical units.
        scene()->setPhysicalUnits(true);

// glTF cameras are imported disabled.
        _cameras = entity->findComponents<CameraComponent>();
        for (auto* component : _cameras) {
            component->camera()->setAspectRatioMode(AspectRatioMode::ASPECT_AUTO);

            component->camera()->setAperture(kAperture);
            component->camera()->setShutter(kShutter);
            component->camera()->setSensitivity(kSensitivity);
        }

// glTF lights are imported disabled.
        for (auto* component : entity->findComponents<LightComponent>()) {
            component->setEnabled(true);
        }

        spdlog::info("GLB: {} cameras, {} lights, exposure {}", _cameras.size(),
            entity->findComponents<LightComponent>().size(),
            _cameras.empty() ? 0.0f : scene()->exposureFor(_cameras.front()->camera()));
        if (_cameras.empty()) {
            spdlog::error("{} has no cameras", kModel);
            return false;
        }
        return true;
    }

    void update(const float dt) override
    {
        _time -= dt;

        // Change the camera every few seconds.
        if (_time <= 0.0f) {
            _time = kSwitchInterval;

            _cameras[_activeCamera]->setEnabled(false);

            _activeCamera = (_activeCamera + 1) % _cameras.size();
            _cameras[_activeCamera]->setEnabled(true);
        }
    }

private:
    std::unique_ptr<Asset> _asset;
    std::vector<CameraComponent*> _cameras;
    size_t _activeCamera = 0;
    float _time = 0.0f;
};

VISUTWIN_EXAMPLE_MAIN(GlbLoaderExample)

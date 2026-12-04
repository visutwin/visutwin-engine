// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// An original scene (upstream has no atmosphere model): the Hillaire atmosphere's sky over a field
// of towers reaching 30 km, at 10 m a world unit, the sun moving from noon to below the horizon.
// The towers fade into the air behind them (aerial perspective); the Nishita sky, for comparison,
// has no air in front of geometry.
//
// Keys:
//   M      Hillaire / Nishita (Hillaire)
//   A      aerial perspective on / off (on)
//   Space  pause / resume the sun
//   Up / Down  raise / lower the sun (pauses it)
// VISUTWIN_ATMOSPHERE_SUN=<degrees> starts the sun paused at that elevation (for captures).
//
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include "exampleApp.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/render/renderComponent.h"
#include "scene/atmosphere.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

namespace
{
    constexpr float kMetresPerUnit = 10.0f;
    constexpr float kCameraHeight = 15.0f;     // 150 m
    constexpr float kSunAzimuth = 35.0f;       // degrees from -Z toward +X
    constexpr float kDayPeriod = 40.0f;        // seconds, noon to dusk and back
}

class AtmosphereExample final : public ExampleApp
{
public:
    AtmosphereExample() : ExampleApp({}) {}

protected:
    bool create() override
    {
        scene()->setAmbientLight(0.25f, 0.3f, 0.4f);
        scene()->setToneMapping(TONEMAP_ACES);

        const auto makeMaterial = [this](const Color& color) {
            auto material = std::make_shared<StandardMaterial>();
            material->setDiffuse(color);
            _materials.push_back(material);
            return material.get();
        };
        StandardMaterial* ground = makeMaterial(Color(0.32f, 0.36f, 0.26f, 1.0f));
        StandardMaterial* tower = makeMaterial(Color(0.7f, 0.68f, 0.64f, 1.0f));

        Entity* floor = createPrimitive("plane", ground, Vector3(0.0f, 0.0f, -2500.0f), Vector3(8000.0f, 1.0f, 8000.0f));
        floor->setName("Ground");
        if (auto* render = floor->findComponent<RenderComponent>()) {
            render->setCastShadows(false);
        }

        // Towers in rows receding to 30 km, each row wider and its towers taller.
        int index = 0;
        for (int row = 0; row < 12; ++row) {
            const float t = static_cast<float>(row) / 11.0f;
            const float z = -40.0f - 3000.0f * t * t;
            const int columns = 5 + row;
            const float spread = 60.0f + 900.0f * t;
            for (int column = 0; column < columns; ++column) {
                const float x = (static_cast<float>(column) / static_cast<float>(columns - 1) - 0.5f) * 2.0f * spread +
                    std::sin(static_cast<float>(index) * 2.3f) * 8.0f;
                const float height = 10.0f + 40.0f * t + 12.0f * (0.5f + 0.5f * std::sin(static_cast<float>(index) * 1.7f));
                const float width = 4.0f + 10.0f * t;
                Entity* box = createPrimitive("box", tower, Vector3(x, height * 0.5f, z), Vector3(width, height, width));
                box->setName("Tower-" + std::to_string(index++));
            }
        }

        _sun = createDirectionalLight(Vector3(-45.0f, kSunAzimuth, 0.0f), Color(1.0f, 1.0f, 1.0f, 1.0f), 1.5f);
        if (auto* light = _sun->findComponent<LightComponent>()) {
            light->setCastShadows(true);
            light->setShadowDistance(400.0f);
            light->setShadowResolution(2048);
        }

        Entity* cameraEntity = createCamera(Vector3(0.0f, kCameraHeight, 30.0f), Vector3(4.0f, 0.0f, 0.0f));
        if (auto* camera = cameraEntity->findComponent<CameraComponent>()) {
            camera->camera()->setNearClip(0.5f);
            camera->camera()->setFarClip(12000.0f);
        }

        Scene* s = scene().get();
        AtmosphereUniforms block = s->atmosphereUniforms();
        block.planetCenter[1] = -(block.planetRadius + kCameraHeight * kMetresPerUnit);
        s->setAtmosphereUniforms(block);
        s->setAtmosphereModel(AtmosphereModel::Hillaire);
        s->hillaireAtmosphere().metresPerUnit = kMetresPerUnit;
        s->setAtmosphereEnabled(true);

        if (const char* sun = std::getenv("VISUTWIN_ATMOSPHERE_SUN"); sun && *sun) {
            _elevation = static_cast<float>(std::atof(sun));
            _paused = true;
        }
        applySun();
        spdlog::info("Keys: M Hillaire / Nishita, A aerial perspective, Space pause the sun, Up / Down move it");
        return true;
    }

    void update(const float dt) override
    {
        if (!_paused) {
            _time += dt;
            // Noon (60 degrees) to 6 degrees below the horizon and back.
            const float phase = 0.5f - 0.5f * std::cos(_time * 2.0f * std::numbers::pi_v<float> / kDayPeriod);
            _elevation = 60.0f - 66.0f * phase;
        }
        if (const auto* keyboard = engine()->keyboard()) {
            Scene* s = scene().get();
            if (keyboard->wasPressed(Key::M)) {
                const bool hillaire = s->atmosphereModel() == AtmosphereModel::Hillaire;
                s->setAtmosphereModel(hillaire ? AtmosphereModel::Nishita : AtmosphereModel::Hillaire);
                spdlog::info("Atmosphere: {}", hillaire ? "Nishita" : "Hillaire");
            } else if (keyboard->wasPressed(Key::A)) {
                auto& settings = s->hillaireAtmosphere();
                settings.aerialPerspective = !settings.aerialPerspective;
                spdlog::info("Aerial perspective {}", settings.aerialPerspective ? "on" : "off");
            } else if (keyboard->wasPressed(Key::Space)) {
                _paused = !_paused;
            }
            if (keyboard->isPressed(Key::Up) || keyboard->isPressed(Key::Down)) {
                _paused = true;
                _elevation = std::clamp(_elevation + (keyboard->isPressed(Key::Up) ? 15.0f : -15.0f) * dt, -10.0f, 90.0f);
            }
        }
        applySun();
    }

private:
    /// The light and the atmosphere's sun along one direction; the light dims as the sun sets.
    void applySun()
    {
        _sun->setLocalEulerAngles(-(90.0f - _elevation), kSunAzimuth, 0.0f);
        auto* light = _sun->findComponent<LightComponent>();
        if (!light) {
            return;
        }
        light->setIntensity(1.5f * std::clamp(std::sin(_elevation * std::numbers::pi_v<float> / 180.0f) * 3.0f, 0.0f, 1.0f));
        const Vector3 toSun = light->direction() * -1.0f;
        AtmosphereUniforms block = scene()->atmosphereUniforms();
        block.sunDirection[0] = toSun.getX();
        block.sunDirection[1] = toSun.getY();
        block.sunDirection[2] = toSun.getZ();
        scene()->setAtmosphereUniforms(block);
    }

    std::vector<std::shared_ptr<StandardMaterial>> _materials;
    Entity* _sun = nullptr;
    float _time = 0.0f;
    float _elevation = 60.0f;
    bool _paused = false;
};

VISUTWIN_EXAMPLE_MAIN(AtmosphereExample)

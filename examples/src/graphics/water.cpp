// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2026
//
// Port of upstream graphics/water.
//
// A water surface rendered by the Water script around two copies of the tropical island: planar
// reflection and refraction, depth absorption, foam, Gerstner waves, caustics and an underwater
// view, with the camera frame's DynamicSkyEffect steering the sun by the time of day.
//
// Keys stand in for upstream's controls panel:
//   [ / ]  the time of day -/+ 0.5 h
//   P      the water preset, cycled tropical / ocean / murky
//   R      the reflection, cycled planar / sky / none
//   F      refraction on / off
//   D      depth effects on / off
//   O      foam on / off
//   C      caustics on / off
//   W      waves on / off
// VISUTWIN_WATER_HOUR=h starts at that hour.
//
// DEVIATIONS:
// - the island's textures are the same pixels re-encoded from WebP to PNG
//   (assets/models/tropical-island.credits.txt).
// - the camera uses the examples' orbit controls with upstream's focus point and ranges.
//
// @credit Tropical Island by Elin, Sketchfab, CC BY 4.0
// @credit Caustic Lighting by Davis3D, OpenGameArt, CC0
//
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <set>
#include <vector>

#include "core/math/curve.h"
#include "extras/script/cameraControls.h"
#include "scene/graphics/dynamicSkyEffect.h"
#include "extras/script/water.h"
#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "framework/components/render/primitiveGeometry.h"
#include "scene/constants.h"
#include "scene/layer.h"
#include "scene/composition/layerComposition.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"

using namespace visutwin::canvas;

namespace
{
    // The layer of the water, which its internal cameras do not render.
    constexpr int LAYERID_WATER = 100;

    struct WaterPreset
    {
        const char* name;
        Color shallowColor;
        Color deepColor;
        float depthFade;
    };

    const WaterPreset kPresets[] = {
        {"tropical", Color(0.6f, 0.9f, 0.85f, 1.0f), Color(0.03f, 0.16f, 0.24f, 1.0f), 3.0f},
        {"ocean", Color(0.35f, 0.55f, 0.6f, 1.0f), Color(0.01f, 0.06f, 0.12f, 1.0f), 6.0f},
        {"murky", Color(0.5f, 0.55f, 0.35f, 1.0f), Color(0.1f, 0.14f, 0.05f, 1.0f), 1.2f},
    };

    Curve smoothstepCurve(const std::vector<float>& keys)
    {
        Curve curve(keys);
        curve.type = CURVE_SMOOTHSTEP;
        return curve;
    }
}

class WaterExample final: public ExampleApp
{
public:
    WaterExample(): ExampleApp({}) {}

protected:
    bool create() override
    {
        _island = std::make_unique<Asset>("island", AssetType::CONTAINER, assetPath("models/tropical-island.glb"));
        _normal = std::make_unique<Asset>("normal", AssetType::TEXTURE, assetPath("textures/normal-map.png"));
        _caustics = std::make_unique<Asset>("caustics", AssetType::TEXTURE, assetPath("textures/caustics.jpg"));
        ContainerResource* container = _island->resourceAs<ContainerResource>();
        if (!container) {
            spdlog::error("Failed to load the island");
            return false;
        }

// After the world's transparent sublayer, so the internal cameras can leave it out.
        const auto layers = scene()->layers();
        const auto worldLayer = layers->getLayerById(LAYERID_WORLD);
        auto waterLayer = std::make_shared<Layer>("Water", LAYERID_WATER);
        layers->insert(waterLayer, layers->getTransparentIndex(worldLayer) + 1);

        Entity* island = container->instantiateRenderEntity();
        root()->addChild(island);

// A wrapper carries the transform; the instance root keeps the model's own.
        auto* island2 = new Entity();
        island2->setName("Island2");
        island2->setEngine(engine());
        island2->addChild(container->instantiateRenderEntity());
        island2->setLocalPosition(15.5f, -0.59f, -10.9f);
        island2->setLocalEulerAngles(0.0f, 140.0f, 0.0f);
        root()->addChild(island2);
        for (Entity* entity : {island, island2}) {
            for (auto* render : entity->findComponents<RenderComponent>()) {
                render->setCastShadows(true);
                render->setReceiveShadows(true);
            }
        }

// The textures have lighting baked in, so the albedo is dimmed (the copies share materials).
        for (auto* render : island->findComponents<RenderComponent>()) {
            for (auto* meshInstance : render->meshInstances()) {
                if (auto* material = dynamic_cast<StandardMaterial*>(meshInstance->material())) {
                    _islandMaterials.insert(material);
                }
            }
        }
        for (StandardMaterial* material : _islandMaterials) {
            material->setDiffuse(Color(0.55f, 0.55f, 0.55f, 1.0f));
        }

// The water limits the fog to fragments below its level.
        scene()->setFogEnabled(true);
        scene()->setFogType(FogType::FOG_EXP);

        _sun = createDirectionalLight(Vector3(0.0f, 0.0f, 0.0f), Color(1.0f, 1.0f, 1.0f, 1.0f), 1.3f, true);
        _sun->setName("Sun");
        if (auto* light = _sun->findComponent<LightComponent>()) {
            light->setShadowBias(0.2f);
            light->setShadowNormalBias(0.05f);
            light->setShadowDistance(120.0f);
        }

        _camera = createCamera(Vector3(35.0f, 13.0f, 42.0f));
        _camera->setName("MainCamera");
        _cameraComp = _camera->findComponent<CameraComponent>();
        _cameraComp->setLayers({LAYERID_WORLD, LAYERID_DEPTH, LAYERID_SKYBOX, LAYERID_WATER, LAYERID_UI});
        _cameraComp->camera()->setFov(60.0f);
        _cameraComp->camera()->setFarClip(3000.0f);
        _cameraComp->setToneMapping(TONEMAP_NEUTRAL);

        _sky = std::make_shared<DynamicSkyEffect>();
        _sky->setLight(_sun->findComponent<LightComponent>());
        _sky->sunIntensity = 1.3f;
        _sky->moonIntensity = 0.4f;
        _sky->luminance = 3.5f;
        _cameraComp->addFrameEffect(_sky);
        auto rendering = _cameraComp->rendering();
        rendering.bloomBlurLevel = 16;
        _cameraComp->setRendering(rendering);
        if (auto* controls = addOrbitControls(_camera, Vector3(8.0f, 0.0f, -5.0f))) {
            controls->setPitchRange(Vector2(-90.0f, 89.0f));
            controls->setZoomRange(Vector2(2.0f, 150.0f));
            controls->storeResetState();
        }

// Tessellated so the waves can displace it, denser near the centre.
        _waterMesh = createMeshFromGeometry(device(), createCircleGeometry(1200.0f, 180, 150, 2.6f));
        _waterPlaceholder = std::make_shared<StandardMaterial>();
        auto* water = new Entity();
        water->setName("Water");
        water->setEngine(engine());
        if (auto* render = static_cast<RenderComponent*>(water->addComponent<RenderComponent>())) {
            render->setLayers({LAYERID_WATER});
            render->setCastShadows(false);
            auto meshInstance = std::make_unique<MeshInstance>(_waterMesh.get(), _waterPlaceholder.get(), water);
            meshInstance->setCastShadows(false);
            render->addMeshInstance(std::move(meshInstance));
        }
        water->setLocalPosition(0.0f, -0.62f, 0.0f);
        root()->addChild(water);

        water->addComponent<ScriptComponent>();
        _water = water->script()->create<Water>();
        _water->setCameraEntity(_camera);
        _water->setLightEntity(_sun);
        _water->normalMap = _normal->resourceAs<Texture>();
        _water->causticsMap = _caustics->resourceAs<Texture>();

        // Upstream's initial control values.
        _water->reflectionStrength = 1.0f;
        _water->skyBlur = 0.0f;
        _water->distortion = 0.03f;
        _water->opacity = 0.8f;
        _water->clipBias = 0.1f;
        _water->textureScale = 0.5f;
        _water->shoreSoftness = 0.3f;
        _water->bumpiness = 0.4f;
        _water->rippleTiling = 0.08f;
        _water->rippleSpeed = 0.05f;
        _water->fresnelPower = 5.0f;
        _water->specularPower = 256.0f;
        _water->specularIntensity = 1.0f;
        _water->diffuseIntensity = 0.35f;
        _water->foamDepth = 0.5f;
        _water->causticsStrength = 4.0f;
        _water->causticsTiling = 0.1f;
        _water->causticsSpeed = 0.04f;
        _water->causticsDepth = 4.9f;
        _water->snellWindow = 0.6f;
        _water->waves = true;
        _water->waveAmplitude = 0.12f;
        _water->waveLength = 12.0f;
        _water->waveSpeed = 1.0f;
        _water->waveSteepness = 0.4f;
        _water->waveDirection = 0.0f;
        _water->swellAmplitude = 0.25f;
        _water->swellLength = 35.0f;
        _water->swellSpeed = 1.0f;
        _water->swellDirection = 40.0f;
        scene()->setFogDensity(0.068f);

        if (const char* hour = std::getenv("VISUTWIN_WATER_HOUR")) {
            _hour = static_cast<float>(std::atof(hour));
        }
        applyPreset();
        applyCaustics();
        applyTimeOfDay();

        spdlog::info("Controls: [ ] hour, P preset, R reflection, F refraction, D depth effects, O foam, "
                     "C caustics, W waves");
        return true;
    }

    bool onEvent(const SDL_Event& event) override
    {
        if (event.type != SDL_EVENT_KEY_DOWN || !_water) {
            return false;
        }
        switch (event.key.key) {
        case SDLK_LEFTBRACKET: _hour = std::fmod(_hour + 23.5f, 24.0f); applyTimeOfDay(); break;
        case SDLK_RIGHTBRACKET: _hour = std::fmod(_hour + 0.5f, 24.0f); applyTimeOfDay(); break;
        case SDLK_P: _preset = (_preset + 1) % std::size(kPresets); applyPreset(); break;
        case SDLK_R:
            _water->reflectionSource = _water->reflectionSource == WaterReflection::Planar ? WaterReflection::Sky
                : _water->reflectionSource == WaterReflection::Sky ? WaterReflection::None : WaterReflection::Planar;
            break;
        case SDLK_F: _water->refraction = !_water->refraction; break;
        case SDLK_D: _water->depthEffects = !_water->depthEffects; break;
        case SDLK_O: _water->foam = !_water->foam; break;
        case SDLK_C: _causticsOn = !_causticsOn; applyCaustics(); break;
        case SDLK_W: _water->waves = !_water->waves; break;
        default: return false;
        }
        spdlog::info("hour {:.1f}, preset {}, reflection {}, refraction {}, depth effects {}, foam {}, caustics {}, "
                     "waves {}", _hour, kPresets[_preset].name,
            _water->reflectionSource == WaterReflection::Planar ? "planar"
                : _water->reflectionSource == WaterReflection::Sky ? "sky" : "none",
            _water->refraction, _water->depthEffects, _water->foam, _causticsOn, _water->waves);
        return true;
    }

// Holds the graphics device: released while the engine is alive.
    void destroy() override
    {
        _sky.reset();
    }

private:
    void applyTimeOfDay()
    {
        const float elevation = _elevationCurve.value(_hour);
        _sky->elevation = elevation;
        _sky->azimuth = _hour / 24.0f * 360.0f;

        const float t = std::clamp((elevation + 2.0f) / 14.0f, 0.0f, 1.0f);
        _fogDayFactor = 0.05f + 0.95f * t * t * (3.0f - 2.0f * t);
        applyFogColor();

        auto rendering = _cameraComp->rendering();
        rendering.bloomIntensity = _bloomCurve.value(std::max(elevation, 0.0f));
        _cameraComp->setRendering(rendering);
    }

    void applyFogColor()
    {
        scene()->setFogColor(Color(_fogColor[0] * _fogDayFactor, _fogColor[1] * _fogDayFactor,
            _fogColor[2] * _fogDayFactor, 1.0f));
    }

// Upstream also derives a fog from the preset, then restores the initial values, so the initial
// preset leaves the fog as set.
    void applyPreset()
    {
        const WaterPreset& preset = kPresets[_preset];
        _water->shallowColor = preset.shallowColor;
        _water->deepColor = preset.deepColor;
        _water->depthFade = preset.depthFade;
        if (_presetApplied) {
            const float brightness = 0.35f;
            _fogColor[0] = preset.deepColor.r + (preset.shallowColor.r - preset.deepColor.r) * brightness;
            _fogColor[1] = preset.deepColor.g + (preset.shallowColor.g - preset.deepColor.g) * brightness;
            _fogColor[2] = preset.deepColor.b + (preset.shallowColor.b - preset.deepColor.b) * brightness;
            scene()->setFogDensity(0.45f / preset.depthFade);
            applyFogColor();
        }
        _presetApplied = true;
    }

    void applyCaustics()
    {
        for (StandardMaterial* material : _islandMaterials) {
            Water::applyUnderwaterEffects(*material, true, _causticsOn);
        }
    }

    std::unique_ptr<Asset> _island;
    std::unique_ptr<Asset> _normal;
    std::unique_ptr<Asset> _caustics;
    std::set<StandardMaterial*> _islandMaterials;
    std::shared_ptr<Mesh> _waterMesh;
    std::shared_ptr<StandardMaterial> _waterPlaceholder;
    Entity* _sun = nullptr;
    Entity* _camera = nullptr;
    CameraComponent* _cameraComp = nullptr;
    std::shared_ptr<DynamicSkyEffect> _sky;
    Water* _water = nullptr;

    Curve _elevationCurve = smoothstepCurve({0.0f, -60.0f, 6.0f, 0.0f, 12.0f, 60.0f, 18.0f, 0.0f, 24.0f, -90.0f});
    Curve _bloomCurve = smoothstepCurve({0.0f, 0.005f, 5.0f, 0.001f, 8.0f, 0.001f, 90.0f, 0.002f});

    float _hour = 10.0f;
    size_t _preset = 0;
    bool _presetApplied = false;
    bool _causticsOn = true;
    float _fogColor[3] = {0.165f, 0.549f, 0.596f};
    float _fogDayFactor = 1.0f;
};

VISUTWIN_EXAMPLE_MAIN(WaterExample)

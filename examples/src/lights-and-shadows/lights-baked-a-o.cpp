// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 14.07.2026
//
// Port of upstream lights-and-shadows/lights-baked-a-o: house.glb (a UV1 unwrap, no textures)
// baked on the GPU with soft sun shadows and ambient occlusion from virtual sky lights; the house is
// masked out of realtime lighting, so its look comes from the bake alone. Upstream's HUD toggles
// are keys, each re-baking; L toggles the lightmaps, C runs the CPU ray-traced baker (a reference,
// not upstream's). Esc quits.
//
// DEVIATIONS: the HUD's numeric fields keep their defaults; the lights' shadow bias is 0.05 where
// upstream's is 0.2 (see addBakeLight).
//
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "extras/script/cameraControls.h"
#include "exampleApp.h"
#include "core/math/quaternion.h"
#include "core/shape/boundingBox.h"
#include "framework/assets/asset.h"
#include "framework/lightmapper/gpuLightmapper.h"
#include "framework/lightmapper/lightmapper.h"
#include "framework/lightmapper/lightmapUnwrap.h"
#include "platform/graphics/texture.h"
#include "scene/constants.h"
#include "scene/meshInstance.h"

using namespace visutwin::canvas;

const Color AMBIENT_LIGHT(0.1f, 0.3f, 0.4f, 1.0f);

// A light entity's euler angles to the world direction it emits along (down its -Y axis).
Vector3 eulerToDirection(const float x, const float y, const float z)
{
    return (Quaternion::fromEulerAngles(x, y, z) * Vector3(0.0f, -1.0f, 0.0f)).normalized();
}

// Gather every mesh instance under `entity` (all render components in the subtree).
std::vector<MeshInstance*> collectMeshInstances(Entity* entity)
{
    std::vector<MeshInstance*> out;
    if (!entity) {
        return out;
    }
    for (auto* render : entity->findComponents<RenderComponent>()) {
        if (!render || !render->entity()) {
            continue;
        }
        auto* owner = render->entity();
        if (owner != entity && !owner->isDescendantOf(entity)) {
            continue;
        }
        for (auto* mi : render->meshInstances()) {
            if (mi && mi->mesh()) {
                out.push_back(mi);
            }
        }
    }
    return out;
}

class LightmapBakeExample final: public ExampleApp
{
public:
    LightmapBakeExample()
        : ExampleApp({}) {}

protected:
    bool create() override
    {
        scene()->setSkyboxMip(3);
        scene()->setSkyboxIntensity(0.6f);
        scene()->setAmbientLight(AMBIENT_LIGHT.r, AMBIENT_LIGHT.g, AMBIENT_LIGHT.b);

        _helipad = std::make_unique<Asset>(
            "helipad-env-atlas",
            AssetType::TEXTURE,
            assetPath("cubemaps/helipad-env-atlas.png"),
            AssetData{ .type = TextureType::TEXTURETYPE_RGBP, .mipmaps = false }
        );
        _house = std::make_unique<Asset>(
            "house", AssetType::CONTAINER, assetPath("models/house.glb"));

        Texture* helipadTexture = _helipad->resourceAs<Texture>();
        if (!helipadTexture) {
            spdlog::error("Failed to load helipad env atlas");
            return false;
        }
        scene()->setEnvAtlas(helipadTexture);

        ContainerResource* houseContainer = _house->resourceAs<ContainerResource>();
        if (!houseContainer) {
            spdlog::error("Failed to load house model");
            return false;
        }
        auto* houseEntity = houseContainer->instantiateRenderEntity();
        houseEntity->setLocalScale(100.0f, 100.0f, 100.0f);
        root()->addChild(houseEntity);

        _houseBounds = entityBounds(houseEntity);

        // VISUTWIN_LIGHTMAP_UNWRAP=<atlas size> replaces the model's authored UV1 by a generated unwrap
        // and bakes at that size, for comparing the two.
        if (const char* value = std::getenv("VISUTWIN_LIGHTMAP_UNWRAP"); value && *value) {
            _unwrapResolution = std::clamp(std::atoi(value), 64, 4096);
            LightmapUnwrapOptions unwrapOptions;
            unwrapOptions.resolution = _unwrapResolution;
            int replaced = 0;
            for (auto* render : houseEntity->findComponents<RenderComponent>()) {
                replaced += unwrapRenderLightmapUvs(*device(), *render, unwrapOptions);
            }
            spdlog::info("Lightmap UVs generated for {} mesh instance(s) at {} texels", replaced, _unwrapResolution);
        }

        _houseMeshes = collectMeshInstances(houseEntity);
        spdlog::info("House has {} mesh instance(s)", _houseMeshes.size());

        // ── Bake the house lightmaps ─────────────────────────────────────────────
        _lightmapper = std::make_unique<Lightmapper>(device().get());

        // Upstream's bake-only lights (affectDynamic false, bake true) are MASK_BAKE here. The CPU baker
        // takes its own copies of the same values.
        _directionalLight = addBakeLight("Directional", LightType::LIGHTTYPE_DIRECTIONAL,
            Color(0.7f, 0.7f, 0.5f), 1.6f, Vector3(0.0f, 0.0f, 0.0f), Vector3(-55.0f, 0.0f, -30.0f), 0.0f);
        _directionalLight->setShadowDistance(100.0f);
        _directionalLight->setShadowResolution(2048);
        _omniLight = addBakeLight("Omni", LightType::LIGHTTYPE_OMNI, Color(1.0f, 1.0f, 0.0f),
            0.9f, Vector3(-4.0f, 10.0f, 5.0f), Vector3(0.0f, 0.0f, 0.0f), 25.0f);
        _omniLight->setShadowDistance(25.0f);
        _omniLight->setShadowResolution(512);
        _spotLight = addBakeLight("Spot", LightType::LIGHTTYPE_SPOT, Color(1.0f, 0.0f, 0.0f),
            2.5f, Vector3(-5.0f, 10.0f, -7.5f), Vector3(0.0f, 0.0f, 0.0f), 10.0f);
        _spotLight->setShadowDistance(50.0f);
        _spotLight->setShadowResolution(512);

        _gpuBakeStart = std::chrono::steady_clock::now();

        // The GPU bake renders the ordinary lit pipeline, so it needs real LightComponents.
        _gpuLightmapper = std::make_unique<GpuLightmapper>(engine());
        _helipadTexture = helipadTexture;

        _sun.type = LightType::LIGHTTYPE_DIRECTIONAL;
        _sun.direction = eulerToDirection(-55.0f, 0.0f, -30.0f);
        _sun.color = Color(0.7f, 0.7f, 0.5f, 1.0f);
        _sun.intensity = 1.6f;
        _sun.castShadows = true;
        _sun.bakeNumSamples = 15;
        _sun.bakeArea = 10.0f;

        _omni.type = LightType::LIGHTTYPE_OMNI;
        _omni.position = Vector3(-4.0f, 10.0f, 5.0f);
        _omni.color = Color(1.0f, 1.0f, 0.0f, 1.0f);
        _omni.intensity = 0.9f;
        _omni.range = 25.0f;
        _omni.castShadows = true;

        // The spot keeps its default rotation, pointing straight down.
        _spot.type = LightType::LIGHTTYPE_SPOT;
        _spot.position = Vector3(-5.0f, 10.0f, -7.5f);
        _spot.direction = Vector3(0.0f, -1.0f, 0.0f);
        _spot.color = Color(1.0f, 0.0f, 0.0f, 1.0f);
        _spot.intensity = 2.5f;
        _spot.range = 10.0f;
        _spot.castShadows = true;

        _bakeOptions.sizeMultiplier = 512.0f;
        _bakeOptions.maxResolution = 1024;
        _bakeOptions.ambient = AMBIENT_LIGHT;               // scene ambient, baked in
        _bakeOptions.skyColor = Color(0.0f, 0.0f, 0.0f, 1.0f);
        _bakeOptions.ambientBake = true;
        _bakeOptions.ambientBakeNumSamples = 20;
        _bakeOptions.ambientBakeSpherePart = 0.4f;          // HUD "hemisphere" on
        _bakeOptions.ambientBakeOcclusionContrast = -0.6f;
        _bakeOptions.ambientBakeOcclusionBrightness = -0.5f;
        _bakeOptions.aoRadius = 40.0f;                      // occlusion ray reach, world units
        _bakeOptions.filterEnabled = true;
        _bakeOptions.filterRange = 10.0f;
        _bakeOptions.filterSmoothness = 0.2f;
        _bakeOptions.dilatePixels = 6;

        // VISUTWIN_LIGHTMAP_CPU=1 makes the first bake the CPU one (key C).
        if (const char* value = std::getenv("VISUTWIN_LIGHTMAP_CPU"); value && value[0] == '1') {
            spdlog::info("Baking house lightmaps on the CPU ({} meshes)...", _houseMeshes.size());
            rebake();
        } else {
            spdlog::info("Baking house lightmaps on the GPU ({} meshes)...", _houseMeshes.size());
            gpuRebake();
        }

        // The start position frames the house: along (40, 20, 40) from its centre, at 1.5 x the largest
        // half extent over sin(fov / 2), capped at 60.
        const Vector3 houseCenter = _houseBounds.center();
        const Vector3 houseHalf = _houseBounds.halfExtents();
        const float houseRadius = std::max({houseHalf.getX(), houseHalf.getY(), houseHalf.getZ()});
        const float framing = std::min(houseRadius * 1.5f / std::sin(0.5f * 45.0f * DEG_TO_RAD), 60.0f);
        auto* camera = createCamera(houseCenter +
            (Vector3(40.0f, 20.0f, 40.0f) - houseCenter).normalized() * framing);
        if (auto* cameraComponent = camera->findComponent<CameraComponent>();
            cameraComponent && cameraComponent->camera()) {
            cameraComponent->camera()->setClearColor(Color(0.4f, 0.45f, 0.5f, 1.0f));
            cameraComponent->camera()->setNearClip(1.0f);
            cameraComponent->camera()->setFarClip(100.0f);
        }

        camera->lookAt(_houseBounds.center());
        if (auto* cameraControls = addOrbitControls(camera, _houseBounds.center())) {
            cameraControls->setPitchRange(Vector2(-90.0f, 90.0f));
            cameraControls->setZoomRange(Vector2(0.01f, 60.0f));
        }

        // Keys stand in for the HUD panels; each one re-bakes.
        spdlog::info("Keys (each re-bakes): 1 directional  2 other lights  3 ambient bake  "
                     "4 hemisphere  5 lightmap filter  6 cubemap  |  "
                     "G GPU bake  C CPU ray-traced bake  L show/hide  |  ESC quits");

        return true;
    }

    bool onEvent(const SDL_Event& event) override
    {
        if (event.type != SDL_EVENT_KEY_DOWN) {
            return false;
        }

        bool bakeSettingChanged = true;
        switch (event.key.key) {
        case SDLK_1:
            _directionalEnabled = !_directionalEnabled;
            spdlog::info("Directional light: {}", _directionalEnabled ? "on" : "off");
            break;
        case SDLK_2:
            _otherLightsEnabled = !_otherLightsEnabled;
            spdlog::info("Other lights (omni + spot): {}", _otherLightsEnabled ? "on" : "off");
            break;
        case SDLK_3:
            _ambientBakeEnabled = !_ambientBakeEnabled;
            spdlog::info("Ambient bake: {}", _ambientBakeEnabled ? "on" : "off");
            break;
        case SDLK_4:
            _hemisphereEnabled = !_hemisphereEnabled;
            spdlog::info("Ambient hemisphere: {}", _hemisphereEnabled ? "on (0.4)" : "off (full sphere)");
            break;
        case SDLK_5:
            _filterEnabled = !_filterEnabled;
            spdlog::info("Lightmap filter: {}", _filterEnabled ? "on" : "off");
            break;
        case SDLK_6:
            // Without the env atlas, the constant ambient colour is what the ambient bake occludes.
            _cubemapEnabled = !_cubemapEnabled;
            scene()->setEnvAtlas(_cubemapEnabled ? _helipadTexture : nullptr);
            spdlog::info("Cubemap: {}", _cubemapEnabled ? "on" : "off");
            break;
        case SDLK_G:
            gpuRebake();
            return true;
        case SDLK_C:
            spdlog::info("CPU ray-traced re-bake...");
            rebake();
            _lightmapOn = true;
            return true;
        case SDLK_L:
            _lightmapOn = !_lightmapOn;
            for (size_t i = 0; i < _houseMeshes.size() && i < _bakedLightmaps.size(); ++i) {
                _houseMeshes[i]->setLightMap(_lightmapOn ? _bakedLightmaps[i] : nullptr);
            }
            spdlog::info("House lightmaps: {}", _lightmapOn ? "ON (baked shadows + AO)" : "OFF");
            return true;
        default:
            bakeSettingChanged = false;
            break;
        }

        if (bakeSettingChanged) {
            gpuRebake();
            return true;
        }
        return false;
    }

    void postRender() override
    {
        if (_gpuLightmapper->baking() && _gpuLightmapper->update()) {
            const auto gpuMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - _gpuBakeStart).count();
            spdlog::info("GPU bake duration: {} ms", gpuMs);
            _bakedLightmaps = _gpuLightmapper->lightmaps();
            _lightmapOn = true;
        }
    }

    void destroy() override
    {
        _gpuLightmapper.reset();
        _lightmapper.reset();
    }

private:
    LightComponent* addBakeLight(const char* name, const LightType type, const Color& color,
        const float intensity, const Vector3& position, const Vector3& eulerAngles,
        const float range) const
    {
        auto* entity = new Entity();
        entity->setName(name);
        entity->setEngine(engine());
        root()->addChild(entity);
        entity->setLocalPosition(position);
        entity->setLocalEulerAngles(eulerAngles.getX(), eulerAngles.getY(), eulerAngles.getZ());

        auto* light = static_cast<LightComponent*>(entity->addComponent<LightComponent>());
        light->setType(type);
        light->setColor(color);
        light->setIntensity(intensity);
        light->setCastShadows(true);
        // DEVIATION: upstream's shadowBias 0.2 becomes a polygon offset of bias * -1000 here, which erases
        // small casters' shadows; 0.05 is the engine's usual value.
        light->setShadowBias(0.05f);
        light->setShadowNormalBias(0.05f);   // JS: normalOffsetBias 0.05
        light->setShadowType(ShadowType::SHADOW_PCF3_32F);
        light->setMask(MASK_BAKE);
        if (range > 0.0f) {
            light->setRange(range);
        }
        return light;
    }

    // Re-bake with the current flags and report the duration.
    void rebake()
    {
        _lightmapper->clear();
        if (_directionalEnabled) {
            _lightmapper->addLight(_sun);
        }
        if (_otherLightsEnabled) {
            _lightmapper->addLight(_omni);
            _lightmapper->addLight(_spot);
        }
        std::vector<Lightmapper::Target> targets;
        std::vector<MeshInstance*> targetInstances;
        for (auto* mi : _houseMeshes) {
            if (auto* node = mi->node()) {
                _lightmapper->addOccluder(*mi->mesh(), node->worldTransform(), mi->material());
                targets.push_back({mi->mesh(), node->worldTransform(), mi->material()});
                targetInstances.push_back(mi);
            }
        }

        _bakeOptions.ambientBake = _ambientBakeEnabled;
        _bakeOptions.ambientBakeSpherePart = _hemisphereEnabled ? 0.4f : 1.0f;
        _bakeOptions.filterEnabled = _filterEnabled;
        // VISUTWIN_LIGHTMAP_BOUNCES=<n> adds n bounces of indirect light.
        if (const char* value = std::getenv("VISUTWIN_LIGHTMAP_BOUNCES"); value && *value) {
            _bakeOptions.bounces = std::clamp(std::atoi(value), 0, 8);
        }
        if (_unwrapResolution > 0) {
            _bakeOptions.sizeMultiplier = 0.0f;
            _bakeOptions.lightmapSize = _unwrapResolution;
        }

        _bakedLightmaps.assign(_houseMeshes.size(), nullptr);

        const auto bakeStart = std::chrono::steady_clock::now();
        auto lightmaps = _lightmapper->bake(targets, _bakeOptions);
        int baked = 0;
        for (size_t t = 0; t < targetInstances.size(); ++t) {
            auto* mi = targetInstances[t];
            const size_t i = static_cast<size_t>(std::find(_houseMeshes.begin(), _houseMeshes.end(), mi) - _houseMeshes.begin());
            auto lightmap = std::move(lightmaps[t]);
            if (!lightmap) {
                continue;
            }
            mi->setMask(MASK_AFFECT_LIGHTMAPPED);
            // Each mesh instance owns its bake, so submeshes sharing a material show their own.
            mi->setLightMap(lightmap);
            _bakedLightmaps[i] = std::move(lightmap);
            ++baked;
        }
        const auto bakeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - bakeStart).count();
        spdlog::info("Bake duration: {} ms ({} lightmapped mesh(es))", bakeMs, baked);
    }

    // The GPU bake costs a single frame; the CPU bake (key C) is the slower reference.
    void gpuRebake()
    {
        _directionalLight->setEnabled(_directionalEnabled);
        _omniLight->setEnabled(_otherLightsEnabled);
        _spotLight->setEnabled(_otherLightsEnabled);

        GpuLightmapper::Options gpuOptions;
        gpuOptions.lightmapSizeMultiplier = 512.0f;   // JS: app.scene.lightmapSizeMultiplier
        gpuOptions.lightmapMaxResolution = 1024;      // JS: app.scene.lightmapMaxResolution
        // VISUTWIN_LIGHTMAP_SEAMS=1 stitches the chart seams and fills the gutters by push-pull.
        if (const char* value = std::getenv("VISUTWIN_LIGHTMAP_SEAMS"); value && value[0] == '1') {
            gpuOptions.seamStitch = true;
        }
        // VISUTWIN_LIGHTMAP_BOUNCES=<n> adds n bounces of indirect light on the CPU.
        if (const char* value = std::getenv("VISUTWIN_LIGHTMAP_BOUNCES"); value && *value) {
            gpuOptions.bounces = std::clamp(std::atoi(value), 0, 8);
        }
        if (_unwrapResolution > 0) {
            // The unwrap's gutter is in texels of its own atlas size.
            gpuOptions.lightmapSizeMultiplier = 0.0f;
            gpuOptions.lightmapSize = _unwrapResolution;
            gpuOptions.lightmapMaxResolution = _unwrapResolution;
        }
        gpuOptions.directionalBakeNumSamples = 15;
        gpuOptions.directionalBakeArea = 10.0f;
        gpuOptions.ambientBake = _ambientBakeEnabled;
        gpuOptions.ambientBakeNumSamples = 20;
        gpuOptions.ambientBakeSpherePart = _hemisphereEnabled ? 0.4f : 1.0f;
        gpuOptions.ambientBakeOcclusionContrast = -0.6f;
        gpuOptions.ambientBakeOcclusionBrightness = -0.5f;
        gpuOptions.lightmapFilterEnabled = _filterEnabled;
        gpuOptions.lightmapFilterRange = 10.0f;
        gpuOptions.lightmapFilterSmoothness = 0.2f;
        gpuOptions.bakeCameraTarget = _houseBounds.center();
        gpuOptions.bakeCameraDistance = std::max(_houseBounds.halfExtents().length() * 2.0f, 50.0f);
        _gpuBakeStart = std::chrono::steady_clock::now();
        _gpuLightmapper->bake(_houseMeshes, gpuOptions);
    }

    std::unique_ptr<Asset> _helipad;
    std::unique_ptr<Asset> _house;

    int _unwrapResolution = 0;   // VISUTWIN_LIGHTMAP_UNWRAP

    std::unique_ptr<Lightmapper> _lightmapper;
    std::unique_ptr<GpuLightmapper> _gpuLightmapper;
    Lightmapper::Options _bakeOptions;
    Lightmapper::Light _sun;
    Lightmapper::Light _omni;
    Lightmapper::Light _spot;

    BoundingBox _houseBounds;
    std::vector<MeshInstance*> _houseMeshes;

    LightComponent* _directionalLight = nullptr;
    LightComponent* _omniLight = nullptr;
    LightComponent* _spotLight = nullptr;

    // The last bake, in _houseMeshes order, so the ON/OFF toggle can put them back.
    std::vector<std::shared_ptr<Texture>> _bakedLightmaps;

    std::chrono::steady_clock::time_point _gpuBakeStart;
    Texture* _helipadTexture = nullptr;   // owned by _helipad

    // HUD toggles; changing one re-bakes.
    bool _directionalEnabled = true;   // data.directional.enabled
    bool _otherLightsEnabled = true;   // data.other.enabled
    bool _ambientBakeEnabled = true;   // data.ambient.ambientBake
    bool _cubemapEnabled = true;       // data.ambient.cubemap
    bool _hemisphereEnabled = true;    // data.ambient.hemisphere -> spherePart 0.4 vs 1
    bool _filterEnabled = true;        // data.settings.lightmapFilterEnabled
    bool _lightmapOn = true;
};

VISUTWIN_EXAMPLE_MAIN(LightmapBakeExample)

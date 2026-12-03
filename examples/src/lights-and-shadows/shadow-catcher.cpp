// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.10.2026
//
// Port of upstream lights-and-shadows/shadow-catcher.
//
// A statue under a projected night sky dome; two directional lights by default only cast its
// shadows onto an invisible shadow catcher, which multiplies the sky behind it. The camera frame
// adds bokeh DOF focused on the statue; the shadow distance follows the camera distance.
//
// HDRI: "St Peter's Square Night" by Poly Haven, CC BY 4.0.
//
// Keys stand in for upstream's control panel:
//   1  Enable: the shadow catcher on/off (default on)
//   2  Affect Scene: the lights light the scene, or only cast shadows (default off)
//   3  Rotate: the two lights turn about the vertical axis (default off)
//   4  DOF: depth of field on/off (default on)
//
// DEVIATIONS:
// - the red light uses PCSS, not upstream's PCF3: the directional filter is per shader variant, so a
//   second light of another type would be left unshadowed.
// - there is no HDR output, so the scene takes upstream's SDR branch, ACES.
//
#include <memory>

#include "exampleApp.h"
#include "extras/script/cameraControls.h"
#include "framework/assets/asset.h"
#include "framework/handlers/containerResource.h"
#include "framework/script/shadowCatcher.h"
#include "platform/input/inputConstants.h"
#include "platform/input/keyboard.h"
#include "scene/composition/layerComposition.h"
#include "scene/constants.h"
#include "scene/graphics/envLighting.h"
#include "scene/meshInstance.h"

using namespace visutwin::canvas;

namespace
{
    // Early in the transparent pass, so the catcher's shadow darkens the background.
    constexpr uint8_t kCatcherDrawBucket = 250;
}

class ShadowCatcherExample final: public ExampleApp
{
public:
    ShadowCatcherExample(): ExampleApp({.hdrDisplay = true}) {}

protected:
    bool create() override
    {
        _statueAsset = std::make_unique<Asset>("statue", AssetType::CONTAINER, assetPath("models/statue.glb"));
        _hdrAsset = std::make_unique<Asset>("hdri", AssetType::TEXTURE, assetPath("hdri/st-peters-square.hdr"),
            AssetData{.mipmaps = false});
        auto* statue = _statueAsset->resourceAs<ContainerResource>();
        auto* hdr = _hdrAsset->resourceAs<Texture>();
        if (!statue || !hdr) {
            spdlog::error("Failed to load the statue or the St Peter's Square HDRI");
            return false;
        }

        // Move the depth layer after World and Skydome, so DOF sees both in the depth buffer.
        if (const auto layers = scene()->layers()) {
            if (const auto depthLayer = layers->getLayerById(LAYERID_DEPTH)) {
                layers->remove(depthLayer);
                layers->insertOpaque(depthLayer, 2);
            }
        }

        _statue = statue->instantiateRenderEntity();
        _statue->setEngine(engine());
        for (auto* render : _statue->findComponents<RenderComponent>()) {
            render->setCastShadows(true);
        }
        _statue->rotate(0.0f, 140.0f, 0.0f);
        root()->addChild(_statue);

        _camera = createCamera(Vector3(35.0f, 12.0f, -17.0f));
        _camera->lookAt(0.0f, 0.0f, 1.0f);
        _cameraComp = _camera->findComponent<CameraComponent>();
        _cameraComp->camera()->setFarClip(500.0f);
        _cameraComp->camera()->setFov(60.0f);
        _cameraComp->setToneMapping(device()->isHdr() ? TONEMAP_NONE : TONEMAP_ACES);

        CameraControls* controls = addOrbitControls(_camera, entityBounds(_statue).center());
        controls->setPitchRange(Vector2(-90.0f, 90.0f));
        controls->setZoomRange(Vector2(0.01f, 500.0f));
        controls->storeResetState();

        _skybox.reset(EnvLighting::generateSkyboxCubemap(device().get(), hdr));
        _envAtlas.reset(EnvLighting::generateAtlas(device().get(), hdr));
        scene()->setSkybox(_skybox.get());
        scene()->setEnvAtlas(_envAtlas.get());

        scene()->setExposure(0.4f);
        scene()->setSkyType(SKYTYPE_DOME);
        scene()->sky()->node()->setLocalScale(Vector3(200.0f, 200.0f, 200.0f));
        scene()->sky()->node()->setLocalPosition(Vector3(0.0f, 0.0f, 0.0f));
        scene()->sky()->setCenter(Vector3(0.0f, 0.05f, 0.0f));

        // Enable depth writing for the sky, for DOF to work on it
        scene()->sky()->setDepthWrite(true);

        _light1 = createDirectionalLight(Vector3(55.0f, -90.0f, 0.0f), Color::YELLOW, 1.0f, true);
        _light1->setName("Light1");
        _light1Comp = _light1->findComponent<LightComponent>();
        _light1Comp->setShadowBias(0.1f);
        _light1Comp->setShadowNormalBias(0.3f);
        _light1Comp->setShadowDistance(50.0f);
        _light1Comp->setShadowResolution(1024);
        _light1Comp->setShadowIntensity(0.4f);
        _light1Comp->setShadowType(SHADOW_PCSS_32F);
        _light1Comp->setPenumbraSize(0.05f);
        _light1Comp->setPenumbraFalloff(4.0f);
        _light1Comp->setShadowSamples(10);
        _light1Comp->setShadowBlockerSamples(10);

        _light2 = createDirectionalLight(Vector3(45.0f, -30.0f, 0.0f), Color::RED, 1.0f, true);
        _light2->setName("Light2");
        _light2Comp = _light2->findComponent<LightComponent>();
        _light2Comp->setShadowBias(0.1f);
        _light2Comp->setShadowNormalBias(0.3f);
        _light2Comp->setShadowDistance(50.0f);
        _light2Comp->setShadowResolution(1024);
        _light2Comp->setShadowIntensity(0.5f);
        // PCSS: see the DEVIATION in the header.
        _light2Comp->setShadowType(SHADOW_PCSS_32F);
        _light2Comp->setPenumbraSize(0.05f);
        _light2Comp->setPenumbraFalloff(4.0f);

        _shadowCatcher = new Entity();
        _shadowCatcher->setEngine(engine());
        _shadowCatcher->setName("ShadowCatcher");
        _shadowCatcher->addComponent<ScriptComponent>();
        _shadowCatcher->script()->create<ShadowCatcher>()->setPlaneScale(50.0f);

        // Just above the dome's ground: with DOF the dome writes depth, which would fight the catcher.
        _shadowCatcher->setLocalPosition(0.0f, 0.01f, 0.0f);
        root()->addChild(_shadowCatcher);

        auto rendering = _cameraComp->rendering();
        _cameraComp->setRendering(rendering);

        auto dof = _cameraComp->dof();
        dof.enabled = true;
        dof.nearBlur = true;
        dof.focusDistance = 30.0f;
        dof.focusRange = 10.0f;
        dof.blurRadius = 7.0f;
        dof.blurRings = 5;
        dof.blurRingPoints = 5;
        dof.highQuality = true;
        _cameraComp->setDof(dof);

        spdlog::info("Keys: 1 = shadow catcher, 2 = affect scene, 3 = rotate lights, 4 = DOF, Esc = quit");
        return true;
    }

    void update(const float dt) override
    {
        handleKeys();

        // The catcher plane exists once its script has initialized
        if (!_catcherBucketSet) {
            for (auto* render : _shadowCatcher->findComponents<RenderComponent>()) {
                for (auto* meshInstance : render->meshInstances()) {
                    meshInstance->setDrawBucket(kCatcherDrawBucket);
                    _catcherBucketSet = true;
                }
            }
        }

        const float distance = _camera->position().distance(_statue->position());
        auto dof = _cameraComp->dof();
        dof.enabled = _dof;
        dof.focusDistance = distance;
        _cameraComp->setDof(dof);

        // Adjust shadow distance to never clip them
        _light1Comp->setShadowDistance(distance + 15.0f);
        _light2Comp->setShadowDistance(distance + 15.0f);

        _shadowCatcher->setEnabled(_catcher);

        if (_rotate) {
            _light1->rotate(0.0f, 20.0f * dt, 0.0f);
            _light2->rotate(0.0f, -30.0f * dt, 0.0f);
        }

        const float intensity = _affectScene ? 1.0f : 0.0f;
        _light1Comp->setIntensity(intensity);
        _light2Comp->setIntensity(intensity);
    }

    void destroy() override
    {
        // The scene borrows both; it is torn down after this
        if (scene()) {
            scene()->setSkybox(nullptr);
            scene()->setEnvAtlas(nullptr);
        }
    }

private:
    void handleKeys()
    {
        const auto* keyboard = engine()->keyboard();
        if (!keyboard) {
            return;
        }
        if (keyboard->wasPressed(Key::Digit1)) {
            _catcher = !_catcher;
            spdlog::info("Shadow catcher: {}", _catcher ? "on" : "off");
        }
        if (keyboard->wasPressed(Key::Digit2)) {
            _affectScene = !_affectScene;
            spdlog::info("Affect scene: {}", _affectScene ? "on" : "off");
        }
        if (keyboard->wasPressed(Key::Digit3)) {
            _rotate = !_rotate;
            spdlog::info("Rotate lights: {}", _rotate ? "on" : "off");
        }
        if (keyboard->wasPressed(Key::Digit4)) {
            _dof = !_dof;
            spdlog::info("DOF: {}", _dof ? "on" : "off");
        }
    }

    std::unique_ptr<Asset> _statueAsset;
    std::unique_ptr<Asset> _hdrAsset;
    std::unique_ptr<Texture> _skybox;
    std::unique_ptr<Texture> _envAtlas;

    Entity* _statue = nullptr;
    Entity* _camera = nullptr;
    CameraComponent* _cameraComp = nullptr;
    Entity* _light1 = nullptr;
    Entity* _light2 = nullptr;
    LightComponent* _light1Comp = nullptr;
    LightComponent* _light2Comp = nullptr;
    Entity* _shadowCatcher = nullptr;
    bool _catcherBucketSet = false;

    // Initial values
    bool _affectScene = false;
    bool _catcher = true;
    bool _rotate = false;
    bool _dof = true;
};

VISUTWIN_EXAMPLE_MAIN(ShadowCatcherExample)

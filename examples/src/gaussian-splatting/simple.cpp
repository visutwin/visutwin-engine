// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Port of upstream's gaussian-splatting/simple: a captured splat on a shadow-receiving ground
// under a PCSS directional light, through the classic gsplat path (instanced EWA quads, CPU sort).
//
// DEVIATION: upstream's `biker` capture has no documented licence; this uses a CC-BY-4.0 capture
// (see tamiya-dt03.txt), its transform fitted to it; the rest of the scene is upstream's.
//
#include <cmath>
#include <memory>

#include "extras/script/cameraControls.h"
#include "exampleApp.h"
#include "framework/components/gsplat/gsplatComponent.h"
#include "framework/components/gsplat/gsplatComponentSystem.h"
#include "platform/input/keyboard.h"
#include "scene/constants.h"
#include "scene/gsplat/gsplatResource.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

// Scene layout: the ground's top is at y = -0.45 + 0.5 = 0.05.
constexpr float GROUND_TOP = 0.05f;
constexpr float SUBJECT_X = -1.5f;

// Fitted to this capture: a 180-degree flip about X (raw 3DGS captures are Y-down), a scale from
// ~17.6 units to a ~2.6-unit subject so the orbit framing carries over, and offsets to ground it.
constexpr float SPLAT_SCALE = 0.148f;

constexpr float ORBIT_DISTANCE = 4.0f;
constexpr float ORBIT_YAW = 32.0f;
constexpr float ORBIT_PITCH = -10.0f;

class GsplatExample final: public ExampleApp
{
public:
    GsplatExample(): ExampleApp({.width = 1200, .height = 800,
        .antialias = false}) {}

protected:
    void configure(AppOptions& options) override
    {
        options.registerComponentSystem<GSplatComponentSystem>();
    }

    bool create() override
    {
        spdlog::info("*** Gaussian Splatting Example ***");

        // No environment: the splat carries its own colour; the light alone lights the ground.
        scene()->setToneMapping(TONEMAP_ACES);

        // -----------------------------------------------------------------------
        // Load the Gaussian splat PLY
        // -----------------------------------------------------------------------
        const std::string splatPath = assetPath("models/tamiya-dt03.compressed.ply");
        spdlog::info("Loading splats from '{}'...", splatPath);
        auto splatResource = GSplatResource::loadPly(splatPath, device());
        if (!splatResource) {
            spdlog::error("Splat PLY load failed");
            return false;
        }

        auto* modelEntity = new Entity();
        modelEntity->setName("splats");
        modelEntity->setEngine(engine());
        root()->addChild(modelEntity);

        auto* gsplatComponent = static_cast<GSplatComponent*>(modelEntity->addComponent<GSplatComponent>());
        gsplatComponent->setResource(splatResource);

        // Flip upright and stand it on the ground at the subject offset.
        // DEVIATION: upstream sets castShadows on the gsplat component; this port does not, so
        // the splat casts no shadow.
        modelEntity->setLocalEulerAngles(180.0f, 0.0f, 0.0f);
        modelEntity->setLocalScale(SPLAT_SCALE, SPLAT_SCALE, SPLAT_SCALE);
        modelEntity->setLocalPosition(SUBJECT_X - 0.049f, GROUND_TOP + 0.443f, -0.031f);

        // Orbit target: upstream's one unit above the base, scaled to this subject's height.
        _pivot = Vector3(SUBJECT_X, GROUND_TOP + 0.5f, 0.0f);

        // -----------------------------------------------------------------------
        // Lights
        // -----------------------------------------------------------------------
        // Single shadow-casting directional light.
        auto* keyLight = createDirectionalLight(Vector3(55.0f, 0.0f, 20.0f),
            Color(1.0f, 1.0f, 1.0f), 1.0f, true);
        if (auto* keyLightComp = keyLight->findComponent<LightComponent>()) {
            keyLightComp->setShadowType(ShadowType::SHADOW_PCSS_32F);
            keyLightComp->setShadowIntensity(0.5f);
            keyLightComp->setShadowSamples(16);
            keyLightComp->setShadowBlockerSamples(16);
            keyLightComp->setShadowResolution(2048);
            keyLightComp->setShadowDistance(10.0f);
            keyLightComp->setShadowBias(0.2f);
            keyLightComp->setShadowNormalBias(0.05f);
            keyLightComp->setPenumbraSize(0.05f);
            keyLightComp->setPenumbraFalloff(4.0f);
        }

        // Ground plane to receive the shadow.
        // StandardMaterial's own setters (setDiffuse ...), not the base factors (AGENTS.md).
        _groundMaterial = std::make_shared<StandardMaterial>();
        _groundMaterial->setDiffuse(Color(0.5f, 0.5f, 0.4f));
        _groundMaterial->setGloss(0.2f);
        _groundMaterial->setMetalness(0.5f);
        _groundMaterial->setUseMetalness(true);

        auto* ground = createPrimitive("box", _groundMaterial.get(),
            Vector3(0.0f, -0.45f, 0.0f), Vector3(10.0f, 1.0f, 10.0f));
        if (auto* groundRender = ground->findComponent<RenderComponent>()) {
            groundRender->setCastShadows(false);
            groundRender->setReceiveShadows(true);
        }

        // -----------------------------------------------------------------------
        // Camera with orbit controls
        // -----------------------------------------------------------------------
        // Place the camera at the orbit pose; setFocusPoint derives the orbit from the CURRENT
        // position without moving it.
        const float yawRad = ORBIT_YAW * DEG_TO_RAD;
        const float pitchRad = ORBIT_PITCH * DEG_TO_RAD;
        auto* cameraEntity = createCamera(Vector3(
            _pivot.getX() + ORBIT_DISTANCE * std::cos(pitchRad) * std::sin(yawRad),
            _pivot.getY() - ORBIT_DISTANCE * std::sin(pitchRad),
            _pivot.getZ() + ORBIT_DISTANCE * std::cos(pitchRad) * std::cos(yawRad)));

        if (auto* cameraComp = cameraEntity->findComponent<CameraComponent>();
            cameraComp && cameraComp->camera()) {
            cameraComp->camera()->setClearColor(Color(0.2f, 0.2f, 0.2f, 1.0f));
        }

        _controls = addOrbitControls(cameraEntity, _pivot);
        if (_controls) {
            _controls->setPitchRange(Vector2(-90.0f, 90.0f));
            _controls->setZoomRange(Vector2(0.01f, 60.0f));
            _controls->storeResetState();
        }

        spdlog::info("Controls: LMB/RMB orbit, Shift/MMB pan, Wheel zoom, F focus, R reset, Esc quit");
        return true;
    }

    void update(const float /*dt*/) override
    {
        const auto* keyboard = engine()->keyboard();
        if (keyboard && _controls && keyboard->wasPressed(Key::F)) {
            _controls->focus(_pivot, ORBIT_DISTANCE);
        }
    }

    void destroy() override
    {
        spdlog::info("*** Gaussian Splatting Example Finished ***");
    }

private:
    std::shared_ptr<StandardMaterial> _groundMaterial;
    CameraControls* _controls = nullptr;
    Vector3 _pivot;
};

VISUTWIN_EXAMPLE_MAIN(GsplatExample)

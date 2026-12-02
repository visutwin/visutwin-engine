// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.10.2026
//
// Port of upstream gaussian-splatting/simple-sh.
//
// A captured skull splat whose colour changes with the view direction: its spherical-harmonics
// bands are evaluated per splat along the camera ray. The skull casts a PCSS shadow onto a box
// ground, its splats clipped at alpha 0.1. Orbit the skull to see the SH colour shift.
//
//
// No keys beyond the orbit camera's (drag to orbit, wheel to zoom, R to reset).
// VISUTWIN_GSPLAT_PLY=<path> loads another PLY in the skull's place (a band-4 file, say).
//
// DEVIATIONS:
// - upstream's control panel picks the splat renderer (CPU or GPU sort); this port keeps the CPU
//   sort (GSplatComponent::setGpuSort is not offered on a key).
// - the alpha clip of 0.1 is the skull's own (GSplatComponent::setAlphaClip), not scene-wide;
//   it applies to the shadow alone, as upstream's.
// - upstream caps the pixel ratio at 2; the examples render at one pixel per point.
//
#include <cmath>
#include <cstdlib>
#include <memory>

#include "extras/script/cameraControls.h"
#include "exampleApp.h"
#include "framework/components/gsplat/gsplatComponent.h"
#include "framework/components/gsplat/gsplatComponentSystem.h"
#include "scene/constants.h"
#include "scene/gsplat/gsplatResource.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

namespace
{
    // The skull's placement, exactly as upstream authors it.
    constexpr float kSkullX = -1.5f;
    constexpr float kSkullY = 0.05f;
    constexpr float kSkullZ = 0.0f;
    constexpr float kSkullScale = 0.7f;

    // The orbit pivot is the skull's position raised by 0.2.
    constexpr float kPivotLift = 0.2f;
    constexpr float kOrbitDistance = 4.0f;
    constexpr float kOrbitYaw = 32.0f;
    constexpr float kOrbitPitch = -10.0f;
    constexpr float kOrbitDistanceMax = 60.0f;
}

class GsplatSphericalHarmonicsExample final: public ExampleApp
{
public:
    GsplatSphericalHarmonicsExample(): ExampleApp({.antialias = false}) {}

protected:
    void configure(AppOptions& options) override
    {
        options.registerComponentSystem<GSplatComponentSystem>();
    }

    bool create() override
    {
        spdlog::info("*** Gaussian Splatting Spherical Harmonics Example ***");

        // -----------------------------------------------------------------------
        // The skull splat, with its SH bands
        // -----------------------------------------------------------------------
        const char* splatOverride = std::getenv("VISUTWIN_GSPLAT_PLY");
        const std::string splatPath = splatOverride && *splatOverride ? std::string(splatOverride)
                                                                       : assetPath("models/skull.compressed.ply");
        spdlog::info("Loading splats from '{}'...", splatPath);
        auto splatResource = GSplatResource::loadPly(splatPath, device());
        if (!splatResource) {
            spdlog::error("Splat PLY load failed");
            return false;
        }
        if (splatResource->data().shBands() == 0) {
            spdlog::warn("'{}' carries no SH bands: the splat colour will not change with the view",
                splatPath);
        }

        auto* skull = new Entity();
        skull->setName("skull");
        skull->setEngine(engine());
        root()->addChild(skull);

        auto* gsplatComponent = static_cast<GSplatComponent*>(skull->addComponent<GSplatComponent>());
        gsplatComponent->setResource(splatResource);
        // The skull casts the light's shadow, its footprints clipped below gaussian alpha 0.1.
        gsplatComponent->setCastShadows(true);
        gsplatComponent->setAlphaClip(0.1f);

        skull->setLocalPosition(kSkullX, kSkullY, kSkullZ);
        skull->setLocalEulerAngles(180.0f, 90.0f, 0.0f);
        skull->setLocalScale(kSkullScale, kSkullScale, kSkullScale);

        _pivot = Vector3(kSkullX, kSkullY + kPivotLift, kSkullZ);

        // -----------------------------------------------------------------------
        // Camera with orbit controls
        // -----------------------------------------------------------------------
        // Start at the orbit pose; CameraControls derives its distance and angles from it.
        const float yawRad = kOrbitYaw * DEG_TO_RAD;
        const float pitchRad = kOrbitPitch * DEG_TO_RAD;
        auto* cameraEntity = createCamera(Vector3(
            _pivot.getX() + kOrbitDistance * std::cos(pitchRad) * std::sin(yawRad),
            _pivot.getY() - kOrbitDistance * std::sin(pitchRad),
            _pivot.getZ() + kOrbitDistance * std::cos(pitchRad) * std::cos(yawRad)));

        if (auto* cameraComp = cameraEntity->findComponent<CameraComponent>()) {
            if (cameraComp->camera()) {
                cameraComp->camera()->setClearColor(Color(0.2f, 0.2f, 0.2f, 1.0f));
            }
            cameraComp->setToneMapping(TONEMAP_ACES);
        }

        if (auto* controls = addOrbitControls(cameraEntity, _pivot)) {
            controls->setPitchRange(Vector2(-90.0f, 90.0f));
            controls->setZoomRange(Vector2(0.01f, kOrbitDistanceMax));
            controls->storeResetState();
        }

        // -----------------------------------------------------------------------
        // Ground to receive the shadow
        // -----------------------------------------------------------------------
        _groundMaterial = std::make_shared<StandardMaterial>();
        _groundMaterial->setDiffuse(Color(0.5f, 0.5f, 0.4f));
        _groundMaterial->setGloss(0.2f);
        _groundMaterial->setMetalness(0.5f);
        _groundMaterial->setUseMetalness(true);

        auto* ground = createPrimitive("box", _groundMaterial.get(),
            Vector3(0.0f, -0.45f, 0.0f), Vector3(10.0f, 1.0f, 10.0f));
        if (auto* groundRender = ground->findComponent<RenderComponent>()) {
            groundRender->setCastShadows(false);
        }

        // -----------------------------------------------------------------------
        // Shadow-casting directional light (splats are unlit; it lights the ground)
        // -----------------------------------------------------------------------
        auto* light = createDirectionalLight(Vector3(55.0f, 90.0f, 20.0f),
            Color(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, true);
        if (auto* lightComp = light->findComponent<LightComponent>()) {
            lightComp->setShadowBias(0.2f);
            lightComp->setShadowNormalBias(0.05f);
            lightComp->setShadowDistance(10.0f);
            lightComp->setShadowIntensity(0.5f);
            lightComp->setShadowResolution(2048);
            lightComp->setShadowType(ShadowType::SHADOW_PCSS_32F);
            lightComp->setPenumbraSize(0.05f);
            lightComp->setPenumbraFalloff(4.0f);
            lightComp->setShadowSamples(16);
            lightComp->setShadowBlockerSamples(16);
        }

        spdlog::info("Controls: drag to orbit, wheel to zoom, R reset, Esc quit");
        return true;
    }

    void destroy() override
    {
        spdlog::info("*** Gaussian Splatting Spherical Harmonics Example Finished ***");
    }

private:
    std::shared_ptr<StandardMaterial> _groundMaterial;
    Vector3 _pivot;
};

VISUTWIN_EXAMPLE_MAIN(GsplatSphericalHarmonicsExample)

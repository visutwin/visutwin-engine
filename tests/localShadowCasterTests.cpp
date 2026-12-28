// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.10.2026
//
// The caster lists of shadowed LOCAL lights: a spot's list equals what its pass would find for
// itself, a list is used only in the frame that prepared it, and the frame's shadow draws are the
// lists. Real engine on a stub device, clustered by default and with --non-clustered.

#include <algorithm>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "framework/applicationStats.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/light/lightComponent.h"
#include "framework/components/light/lightComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/components/componentRegistry.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "scene/frustumUtils.h"
#include "scene/light.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"
#include "scene/renderer/shadowCasterFiltering.h"
#include "support/check.h"
#include "support/stubDevice.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    Entity* addEntity(Engine& engine, const std::string& name)
    {
        auto owned = std::make_unique<Entity>();
        Entity* entity = owned.get();
        entity->setEngine(&engine);
        entity->setName(name);
        engine.root()->addChild(std::move(owned));
        return entity;
    }

    // The reference: every caster in the scene through the caster rules and the shadow camera's frustum.
    std::vector<MeshInstance*> referenceSpotCasters(Engine& engine, Light* light)
    {
        std::vector<MeshInstance*> result;
        LightRenderData* rd = light->getRenderData(nullptr, 0);
        if (!rd || !rd->shadowCamera || !rd->shadowCamera->node()) {
            return result;
        }
        Camera* shadowCamera = rd->shadowCamera.get();
        const Frustum frustum = buildCameraFrustum(shadowCamera, shadowCamera->node());
        std::vector<MeshInstance*> all;
        collectShadowCasters(all, &engine.components());
        for (auto* meshInstance : all) {
            if (meshInstance && meshInstance->visible() &&
                shouldRenderShadowMeshInstance(meshInstance, shadowCamera, frustum)) {
                result.push_back(meshInstance);
            }
        }
        return result;
    }

    bool contains(const std::vector<MeshInstance*>& list, const MeshInstance* meshInstance)
    {
        return std::find(list.begin(), list.end(), meshInstance) != list.end();
    }

    void run(const bool clustered)
    {
        std::cout << (clustered ? "\nclustered lighting (the shadow atlas pass)\n"
                                : "\nnon-clustered lighting (a pass per face)\n");

        auto device = std::make_shared<StubGraphicsDevice>(StubGraphicsDevice::Options{
            .size = {64, 64}, .cpuBuffers = true, .recordDraws = true, .renderTargets = true});
        auto engine = makeTestEngine<RenderComponentSystem, LightComponentSystem, CameraComponentSystem>(device);
        engine->scene()->setClusteredLightingEnabled(clustered);

        Entity* cameraEntity = addEntity(*engine, "Camera");
        cameraEntity->setLocalPosition(0.0f, 2.0f, 14.0f);
        cameraEntity->addComponent<CameraComponent>();

        auto material = std::make_shared<StandardMaterial>();
        std::vector<Entity*> boxes;
        std::vector<MeshInstance*> boxInstances;
        for (int i = 0; i < 3; ++i) {
            Entity* box = addEntity(*engine, "Box" + std::to_string(i));
            box->setLocalPosition(static_cast<float>(i - 1) * 2.5f, 0.0f, 0.0f);
            auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
            render->setMaterial(material.get());
            render->setType("box");
            boxes.push_back(box);
            boxInstances.push_back(render->meshInstances().front());
        }

        // A spot above the middle box shining down (-Y): its 20-degree cone is 1.1 units wide at
        // the box, clear of the neighbours 2 units away.
        Entity* spotEntity = addEntity(*engine, "Spot");
        spotEntity->setLocalPosition(0.0f, 3.0f, 0.0f);
        auto* spot = static_cast<LightComponent*>(spotEntity->addComponent<LightComponent>());
        spot->setType(LightType::LIGHTTYPE_SPOT);
        spot->setOuterConeAngle(20.0f);
        spot->setInnerConeAngle(10.0f);
        spot->setRange(10.0f);
        spot->setCastShadows(true);

        // An omni two units above the LEFT box, range 3: the right box, five units along X, is out of reach.
        Entity* omniEntity = addEntity(*engine, "Omni");
        omniEntity->setLocalPosition(-2.5f, 2.0f, 0.0f);
        auto* omni = static_cast<LightComponent*>(omniEntity->addComponent<LightComponent>());
        omni->setType(LightType::LIGHTTYPE_OMNI);
        omni->setRange(3.0f);
        omni->setCastShadows(true);

        engine->start();
        auto& stats = const_cast<ApplicationStats&>(*engine->stats());
        const auto renderFrame = [&] {
            engine->update(1.0f / 60.0f);
            engine->render();
        };
        const auto listed = [&](Light* light) {
            int count = 0;
            for (int face = 0; face < light->numShadowFaces(); ++face) {
                const LightRenderData* rd = light->getRenderData(nullptr, face);
                if (rd && rd->visibleCastersFrame == device->renderVersion()) {
                    count += static_cast<int>(rd->visibleCasters.size());
                }
            }
            return count;
        };

        renderFrame();
        renderFrame();
        Light* spotLight = spot->light();
        Light* omniLight = omni->light();

        // ── The spot ─────────────────────────────────────────────────────────────
        LightRenderData* spotData = spotLight->getRenderData(nullptr, 0);
        check(spotData && spotData->visibleCastersFrame == device->renderVersion(),
            "the spot's list was prepared in the frame just rendered");
        const auto reference = referenceSpotCasters(*engine, spotLight);
        check(spotData && spotData->visibleCasters == reference,
            "and is the scene's casters through the caster rules and the cone's frustum");
        check(spotData && spotData->visibleCasters.size() == 1 && contains(spotData->visibleCasters, boxInstances[1]),
            "which is the box under it alone (" + std::to_string(spotData ? spotData->visibleCasters.size() : 0) + ")");

        // ── The omni ─────────────────────────────────────────────────────────────
        bool stamped = true;
        bool rightBoxListed = false;
        for (int face = 0; face < 6; ++face) {
            const LightRenderData* rd = omniLight->getRenderData(nullptr, face);
            stamped = stamped && rd && rd->visibleCastersFrame == device->renderVersion();
            rightBoxListed = rightBoxListed || (rd && contains(rd->visibleCasters, boxInstances[2]));
        }
        check(stamped, "all six of the omni's lists were prepared in that frame");
        // Faces look down +X, -X, +Y, -Y, +Z, -Z: face 3 is the one looking down.
        const LightRenderData* down = omniLight->getRenderData(nullptr, 3);
        check(down && contains(down->visibleCasters, boxInstances[0]), "the box under the omni is in its -Y face");
        check(!rightBoxListed, "the box out of its range is in none");

        // ── The passes draw the lists ────────────────────────────────────────────
        const int expected = listed(spotLight) + listed(omniLight);
        check(stats.drawCalls().shadow == expected && expected >= 2,
            "shadow draws = the casters listed (" + std::to_string(stats.drawCalls().shadow) + " of " +
            std::to_string(expected) + ")");

        // A caster the rules reject is in no list, whichever light looks at it.
        static_cast<RenderComponent*>(boxes[1]->findComponent<RenderComponent>())->setCastShadows(false);
        renderFrame();
        check(spotData && spotData->visibleCasters.empty() && spotData->visibleCastersFrame == device->renderVersion(),
            "a box that does not cast leaves the spot's list empty");
        check(stats.drawCalls().shadow == listed(spotLight) + listed(omniLight), "and the draws follow");
        static_cast<RenderComponent*>(boxes[1]->findComponent<RenderComponent>())->setCastShadows(true);

        // A moved caster is tested where it is now, not where a cached bound left it.
        boxes[2]->setLocalPosition(0.0f, 1.0f, 0.0f);
        renderFrame();
        check(spotData && spotData->visibleCasters.size() == 2 && contains(spotData->visibleCasters, boxInstances[2]),
            "a box moved under the spot joins its list");
        boxes[2]->setLocalPosition(2.5f, 0.0f, 0.0f);

        // Blending is not a caster rule: a blended material casts solid depth.
        material->setTransparent(true);
        renderFrame();
        check(spotData && contains(spotData->visibleCasters, boxInstances[1]) &&
              spotData->visibleCasters == referenceSpotCasters(*engine, spotLight),
            "a box with a blended material still casts");
        check(stats.drawCalls().shadow == listed(spotLight) + listed(omniLight), "and is drawn into the shadow");
        material->setTransparent(false);

        // ── A light whose shadow does not render gets no list ────────────────────
        spot->setShadowUpdateMode(ShadowUpdateType::SHADOWUPDATE_NONE);
        renderFrame();
        check(spotData && spotData->visibleCastersFrame != device->renderVersion(),
            "a spot with shadow updates off has no list for the frame");
        check(stats.drawCalls().shadow == listed(omniLight) && listed(spotLight) == 0,
            "and only the omni's casters are drawn (" + std::to_string(stats.drawCalls().shadow) + ")");
        spot->setShadowUpdateMode(ShadowUpdateType::SHADOWUPDATE_REALTIME);
        renderFrame();
        check(spotData && spotData->visibleCastersFrame == device->renderVersion() &&
              spotData->visibleCasters == referenceSpotCasters(*engine, spotLight) &&
              stats.drawCalls().shadow == listed(spotLight) + listed(omniLight),
            "switched back on, it is prepared and drawn again");

        // ── A caster for one light only ──────────────────────────────────────────
        Entity* sunEntity = addEntity(*engine, "Sun");
        auto* sun = static_cast<LightComponent*>(sunEntity->addComponent<LightComponent>());
        sun->setType(LightType::LIGHTTYPE_DIRECTIONAL);
        sun->setCastShadows(true);
        Camera* camera = static_cast<CameraComponent*>(cameraEntity->findComponent<CameraComponent>())->camera();
        const auto inOmni = [&](const MeshInstance* meshInstance) {
            for (int face = 0; face < 6; ++face) {
                const LightRenderData* rd = omniLight->getRenderData(nullptr, face);
                if (rd && contains(rd->visibleCasters, meshInstance)) return true;
            }
            return false;
        };
        const auto inSun = [&](const MeshInstance* meshInstance) {
            const LightRenderData* rd = sun->light()->getRenderData(camera, 0);
            return rd && contains(rd->visibleCasters, meshInstance);
        };
        const auto inSpot = [&](const MeshInstance* meshInstance) { return contains(spotData->visibleCasters, meshInstance); };
        boxes[0]->setLocalPosition(-1.0f, 0.0f, 0.0f);   // reached by all three
        renderFrame();
        const MeshInstance* box = boxInstances[0];
        check(inSpot(box) && inOmni(box) && inSun(box), "a box all three lights reach is in the lists of all");
        boxInstances[0]->setOnlyLight(spotLight);
        renderFrame();
        check(inSpot(box) && !inOmni(box) && !inSun(box), "for the spot only, in the spot's alone");
        boxInstances[0]->setOnlyLight(omniLight);
        renderFrame();
        check(!inSpot(box) && inOmni(box) && !inSun(box), "for the omni only, in the omni's");
        boxInstances[0]->setOnlyLight(sun->light());
        renderFrame();
        check(!inSpot(box) && !inOmni(box) && inSun(box), "for the directional light only, in its");
        boxInstances[0]->setOnlyLight(nullptr);
        renderFrame();
        check(inSpot(box) && inOmni(box) && inSun(box), "and for any again");

        // "point" is another name for the omni.
        const int before = listed(omniLight);
        omni->setType(LightType::LIGHTTYPE_POINT);
        renderFrame();
        renderFrame();
        check(omni->type() == LightType::LIGHTTYPE_POINT && omniLight->numShadowFaces() == 6 && inOmni(box) && listed(omniLight) == before,
            "a point light casts as an omni does");
    }
}

// One lighting mode per process: a second engine in the same process would see the first one's
// boxes and lights.
int main(const int argc, char** argv)
{
    std::cout << std::unitbuf;
    run(!(argc > 1 && std::string(argv[1]) == "--non-clustered"));
    return finish("local shadow casters");
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
// Which draws may be left out while their pipeline builds (Engine::setDeferUnreadyDraws), on a
// stub device whose draw() skips as a backend does when no pipeline is ready: never in the first
// frame, the forward and realtime shadow draws after it, never a camera that opts out or a
// shadow rendered once, and the frame statistics count what was left out.

#include <iostream>
#include <memory>
#include <string>

#include "framework/applicationStats.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/light/lightComponent.h"
#include "framework/components/light/lightComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "scene/materials/standardMaterial.h"
#include "support/check.h"
#include "support/stubDevice.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    /// Every pipeline is still building while `unready` is set.
    class UnreadyPipelineDevice final : public StubGraphicsDevice
    {
    public:
        using StubGraphicsDevice::StubGraphicsDevice;

        bool unready = false;

        void draw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer, const int numInstances,
            const int indirectSlot, const bool first, const bool last) override
        {
            if (unready && drawMayDefer()) {
                noteDeferredDraw();
                return;
            }
            StubGraphicsDevice::draw(primitive, indexBuffer, numInstances, indirectSlot, first, last);
        }
    };

    Entity* addEntity(Engine& engine, const std::string& name)
    {
        auto owned = std::make_unique<Entity>();
        Entity* entity = owned.get();
        entity->setEngine(&engine);
        entity->setName(name);
        engine.root()->addChild(std::move(owned));
        return entity;
    }
}

int main()
{
    std::cout << std::unitbuf;

    auto device = std::make_shared<UnreadyPipelineDevice>(StubGraphicsDevice::Options{
        .size = {64, 64}, .cpuBuffers = true, .recordDraws = true, .renderTargets = true});
    auto engine = makeTestEngine<RenderComponentSystem, LightComponentSystem, CameraComponentSystem>(device);

    Entity* cameraEntity = addEntity(*engine, "Camera");
    cameraEntity->setLocalPosition(0.0f, 0.0f, 12.0f);
    auto* camera = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());

    Entity* lightEntity = addEntity(*engine, "Light");
    lightEntity->setLocalEulerAngles(-60.0f, 0.0f, 0.0f);
    auto* light = static_cast<LightComponent*>(lightEntity->addComponent<LightComponent>());
    light->setType(LightType::LIGHTTYPE_DIRECTIONAL);
    light->setCastShadows(true);

    auto material = std::make_shared<StandardMaterial>();
    for (int i = 0; i < 3; ++i) {
        Entity* box = addEntity(*engine, "Box" + std::to_string(i));
        box->setLocalPosition(static_cast<float>(i - 1) * 2.5f, 0.0f, 0.0f);
        auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
        render->setMaterial(material.get());
        render->setType("box");
    }

    auto& stats = const_cast<ApplicationStats&>(*engine->stats());
    // The draw-call counts are what the renderer issued; the triangles are what the device drew.
    const auto drawn = [&] { return stats.frame().triangles / 12; };
    const auto renderFrame = [&] {
        engine->update(1.0f / 60.0f);
        engine->render();
        std::cout << "    issued forward " << stats.drawCalls().forward << " shadow " << stats.drawCalls().shadow
                  << ", drawn " << drawn() << ", left out " << stats.frame().deferredDraws << "\n";
    };

    check(engine->deferUnreadyDraws(), "deferral is on by default");

    // start() renders the first frame: everything in it is drawn, ready or not.
    device->unready = true;
    engine->start();
    check(device->frameCounters().deferredDraws == 0, "the first frame draws everything");

    renderFrame();
    check(stats.frame().deferredDraws == 6 && drawn() == 0 && stats.drawCalls().forward == 3,
        "after it, the forward and realtime shadow draws wait: 6 left out");

    device->unready = false;
    renderFrame();
    check(stats.frame().deferredDraws == 0 && drawn() == 6, "once ready they are drawn, and the count resets");

    device->unready = true;
    camera->camera()->setDeferUnreadyDraws(false);
    renderFrame();
    check(stats.frame().deferredDraws == 3 && drawn() == 3,
        "a camera that opts out draws everything, its realtime shadow still waits");
    camera->camera()->setDeferUnreadyDraws(true);

    light->setShadowUpdateMode(ShadowUpdateType::SHADOWUPDATE_THISFRAME);
    renderFrame();
    check(stats.frame().deferredDraws == 3 && drawn() == 3 && stats.drawCalls().shadow == 3,
        "a shadow rendered once draws every caster, the forward draws wait");
    renderFrame();
    check(stats.drawCalls().shadow == 0 && stats.frame().deferredDraws == 3, "and is not rendered again");

    engine->setDeferUnreadyDraws(false);
    renderFrame();
    check(stats.frame().deferredDraws == 0 && drawn() == 3, "turned off, nothing waits");

    engine->destroy();
    return finish("draw-deferral");
}

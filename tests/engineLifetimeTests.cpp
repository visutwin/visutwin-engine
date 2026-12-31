// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.11.2026
//
// Engine::destroy() lets go of the graphics device (the program library in its static per-device
// cache holds it): built, rendered and destroyed three times, as a REPL frontend would. While the
// engine runs, a destroyed entity's vertex and index buffers go with it.

#include <algorithm>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "framework/applicationStats.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/light/lightComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/null/nullGraphicsDevice.h"
#include "platform/graphics/vertexBuffer.h"
#include "scene/materials/material.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/shader-lib/programLibrary.h"
#include "support/check.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

int main()
{
    std::cout << std::unitbuf;
    for (int round = 1; round <= 3; ++round) {
        const std::string suffix = " (round " + std::to_string(round) + ")";
        auto device = std::make_shared<NullGraphicsDevice>(64, 64);
        const std::weak_ptr<GraphicsDevice> watch = device;
        auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem, LightComponentSystem>(device);
        check(getProgramLibrary(device) != nullptr && getDefaultMaterial(device) != nullptr,
            "the engine installs a program library and a default material" + suffix);

        Entity* box = addTo(engine->root(), newEntity(engine.get(), "Box"));
        static_cast<RenderComponent*>(box->addComponent<RenderComponent>())->setType("box");
        Entity* camera = addTo(engine->root(), newEntity(engine.get(), "Camera"));
        camera->setLocalPosition(0.0f, 0.0f, 5.0f);
        camera->addComponent<CameraComponent>();
        engine->start();
        engine->update(1.0f / 60.0f);
        engine->render();

        // Two shapes beside the box, drawn and destroyed: the renderer reuses its draw entries from
        // frame to frame, and the two that go unused must not keep the buffers.
        std::vector<std::weak_ptr<VertexBuffer>> vertexBuffers;
        std::vector<std::weak_ptr<IndexBuffer>> indexBuffers;
        std::vector<Entity*> shapes;
        for (const char* type : {"sphere", "cone"}) {
            Entity* shape = addTo(engine->root(), newEntity(engine.get(), type));
            auto* render = static_cast<RenderComponent*>(shape->addComponent<RenderComponent>());
            render->setType(type);
            const Mesh* mesh = render->meshInstances().empty() ? nullptr : render->meshInstances().front()->mesh();
            if (mesh) {
                vertexBuffers.push_back(mesh->getVertexBuffer());
                indexBuffers.push_back(mesh->getIndexBuffer());
            }
            shapes.push_back(shape);
        }
        engine->update(1.0f / 60.0f);
        engine->render();
        const auto alive = [](const auto& watched) { return !watched.expired(); };
        check(vertexBuffers.size() == 2 && std::ranges::all_of(vertexBuffers, alive) &&
            std::ranges::all_of(indexBuffers, alive), "two more shapes are drawn from their own buffers" + suffix);
        check(engine->stats()->drawCalls().forward == 3, "in three forward draws" + suffix);
        for (Entity* shape : shapes) {
            shape->destroy();
        }
        engine->update(1.0f / 60.0f);
        engine->render();
        check(std::ranges::none_of(vertexBuffers, alive) && std::ranges::none_of(indexBuffers, alive),
            "and the buffers are freed once the shapes are destroyed" + suffix);

        engine->destroy();
        check(getProgramLibrary(device) == nullptr && getDefaultMaterial(device) == nullptr,
            "destroying the engine releases both" + suffix);
        engine.reset();
        device.reset();
        check(watch.expired(), "and nothing keeps the device alive after it" + suffix);
    }
    return finish("engine-lifetime");
}

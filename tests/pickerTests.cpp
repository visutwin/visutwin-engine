// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 24.09.2026
//
// Picker::getWorldPoint casts through pixel CENTRES: over an even buffer, pixels 49 and 50 of a
// centred box mirror each other only then (corner rays put 50 on the axis). A ray run backwards
// from the far plane hits the far side. setPick(false) and invisible instances are not candidates.

#include <cmath>
#include <iostream>
#include <memory>
#include <optional>
#include <vector>

#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "framework/graphics/picker.h"
#include "scene/camera.h"
#include "scene/layer.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"
#include "support/check.h"
#include "support/stubDevice.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    Entity* addEntity(Engine& engine)
    {
        auto owned = std::make_unique<Entity>();
        Entity* entity = owned.get();
        entity->setEngine(&engine);
        engine.root()->addChild(std::move(owned));
        return entity;
    }
}

int main()
{
    auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem>(std::make_shared<StubGraphicsDevice>(
        StubGraphicsDevice::Options{.size = {100, 100}, .cpuBuffers = true}));

    auto material = std::make_shared<StandardMaterial>();
    Entity* box = addEntity(*engine);
    box->setLocalScale(4.0f, 4.0f, 1.0f);
    auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
    render->setMaterial(material.get());
    render->setType("box");

    Entity* cameraEntity = addEntity(*engine);
    cameraEntity->setLocalPosition(0.0f, 0.0f, 10.0f);   // looking down -Z at the box
    auto* camera = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());
    camera->camera()->setAspectRatio(1.0f);

    Picker picker(engine.get(), 100, 100, /*depth*/ true);
    picker.prepare(camera, engine->scene().get());

    std::cout << "picked points go through pixel centres\n";
    const auto left = picker.getWorldPoint(49, 50);
    const auto right = picker.getWorldPoint(50, 50);
    const auto above = picker.getWorldPoint(50, 49);
    check(left.has_value() && right.has_value() && above.has_value(), "the box is picked at the screen centre");
    if (left && right && above) {
        std::cout << "    x at pixel 49: " << left->getX() << ", at pixel 50: " << right->getX()
                  << ", z " << right->getZ() << '\n';
        check(right->getX() > 1e-4f, "pixel 50's point is right of the axis, not on it (its centre is at 50.5)");
        check(std::fabs(left->getX() + right->getX()) < 1e-4f,
            "pixels 49 and 50 mirror each other about the screen centre");
        check(std::fabs(above->getY() + right->getY()) < 1e-4f,
            "and rows 49 and 50 do too");
        // The fallback intersects bounding SPHERES: centre 0, radius |(2, 2, 0.5)| around the
        // box's AABB. The hit must be on its CAMERA side, not the far side (z = -2.87).
        const float radius = std::sqrt(2.0f * 2.0f + 2.0f * 2.0f + 0.5f * 0.5f);
        const float x = right->getX();
        const float y = right->getY();
        check(std::fabs(right->getZ() - std::sqrt(radius * radius - x * x - y * y)) < 1e-3f,
            "the point is on the camera side of the picked bounds");
    }

    std::cout << "\nhidden mesh instances are not picked\n";
    {
        MeshInstance* boxInstance = render->meshInstances().empty() ? nullptr : render->meshInstances().front();
        if (check(boxInstance != nullptr, "the box has a mesh instance")) {
            check(picker.getSelectionSingle(50, 50) == boxInstance, "the visible box is picked");
            boxInstance->setVisible(false);
            picker.prepare(camera, engine->scene().get());
            check(picker.getSelectionSingle(50, 50) == nullptr && picker.getSelection(0, 0, 100, 100).empty(),
                "hidden, it is picked nowhere");
            check(!picker.getWorldPoint(50, 50).has_value(), "and gives no world point");
            boxInstance->setVisible(true);
            picker.prepare(camera, engine->scene().get());
            check(picker.getSelectionSingle(50, 50) == boxInstance, "visible again, it is picked again");
        }
    }

    std::cout << "\nmesh instances that opt out of picking are not picked\n";
    {
        MeshInstance* boxInstance = render->meshInstances().empty() ? nullptr : render->meshInstances().front();
        if (check(boxInstance != nullptr, "the box has a mesh instance")) {
            boxInstance->setPick(false);
            picker.prepare(camera, engine->scene().get());
            check(picker.getSelectionSingle(50, 50) == nullptr && !picker.getWorldPoint(50, 50).has_value(),
                "setPick(false): drawn, but neither selected nor giving a world point");
            boxInstance->setPick(true);
            picker.prepare(camera, engine->scene().get());
            check(picker.getSelectionSingle(50, 50) == boxInstance, "setPick(true): picked again");
        }
    }

    // A picker outliving its camera's entity must not read the freed component, in a later
    // pick or its destructor.
    {
        Entity* doomed = addEntity(*engine);
        doomed->setLocalPosition(0.0f, 0.0f, 10.0f);
        auto* doomedCamera = static_cast<CameraComponent*>(doomed->addComponent<CameraComponent>());
        auto shortLived = std::make_unique<Picker>(engine.get(), 100, 100, true);
        shortLived->prepare(doomedCamera, engine->scene().get());
        check(shortLived->getSelectionSingle(50, 50) != nullptr, "a picker sees the box through a camera");
        doomed->destroy();
        { auto freed = doomed->parent()->removeChild(doomed); }
        check(shortLived->getSelectionSingle(50, 50) == nullptr && !shortLived->getWorldPoint(50, 50),
            "after the camera's entity is destroyed it picks nothing");
        shortLived.reset();
        check(true, "and is freed without reaching the camera");
    }

    std::cout << "\na resize drops the prepared results\n";
    {
        Picker resized(engine.get(), 100, 100, /*depth*/ true);
        resized.prepare(camera, engine->scene().get());
        check(resized.getSelectionSingle(50, 50) != nullptr, "prepared at 100x100, the box is picked");
        resized.resize(100, 100);
        check(resized.getSelectionSingle(50, 50) != nullptr, "a resize to the same size keeps the results");
        resized.resize(1920, 1080);
        check(resized.getSelectionSingle(1500, 900) == nullptr && resized.getSelectionSingle(960, 540) == nullptr &&
            resized.getSelection(0, 0, 1920, 1080).empty() && !resized.getWorldPoint(960, 540).has_value(),
            "after a resize nothing is picked until the next prepare (no read past the old buffer)");
        resized.prepare(camera, engine->scene().get());
        check(resized.getSelectionSingle(960, 540) != nullptr, "prepared again, the box is picked at the new centre");
    }

    std::cout << "\nasynchronous queries on a device that cannot read back answer at once\n";
    {
        Picker async(engine.get(), 100, 100, /*depth*/ true);
        async.prepareAsync(camera, engine->scene().get());
        MeshInstance* boxInstance = render->meshInstances().empty() ? nullptr : render->meshInstances().front();
        int answers = 0;
        std::vector<MeshInstance*> selection;
        async.getSelectionAsync(50, 50, 1, 1, [&](const std::vector<MeshInstance*>& picked) {
            ++answers;
            selection = picked;
        });
        check(answers == 1 && selection.size() == 1 && selection.front() == boxInstance,
            "the selection callback runs before the call returns, with the box");
        std::optional<Vector3> point;
        async.getWorldPointAsync(50, 50, [&](const std::optional<Vector3>& picked) {
            ++answers;
            point = picked;
        });
        const auto expected = async.getWorldPoint(50, 50);
        check(answers == 2 && point.has_value() && expected.has_value() &&
            (*point - *expected).length() < 1e-6f, "and the world point callback, with the synchronous point");
        async.getSelectionAsync(0, 0, 1, 1, [&](const std::vector<MeshInstance*>& picked) {
            answers += picked.empty() ? 1 : 0;
        });
        check(answers == 3, "a query that hits nothing is answered with an empty selection");
    }

    // A large batch takes the hashed path: same order, duplicates and nulls dropped.
    {
        Layer layer("Bulk", 2);
        auto shared = std::make_shared<StandardMaterial>();
        std::vector<std::unique_ptr<MeshInstance>> instances;
        std::vector<MeshInstance*> raw;
        for (int i = 0; i < 200; ++i) {
            instances.push_back(std::make_unique<MeshInstance>(static_cast<Mesh*>(nullptr), shared.get()));
            raw.push_back(instances.back().get());
        }
        layer.addMeshInstances({raw[7], raw[3]});
        std::vector<MeshInstance*> batch = raw;
        batch.push_back(raw[0]);
        batch.insert(batch.begin() + 10, nullptr);
        layer.addMeshInstances(batch);
        bool ordered = layer.meshInstances().size() == 200 && layer.meshInstances()[0] == raw[7] &&
            layer.meshInstances()[1] == raw[3];
        size_t next = 2;
        for (int i = 0; ordered && i < 200; ++i) {
            if (i != 7 && i != 3) {
                ordered = layer.meshInstances()[next++] == raw[static_cast<size_t>(i)];
            }
        }
        check(ordered, "a large batch appends each new instance once, in the order given");
        const std::vector<MeshInstance*> half(raw.begin(), raw.begin() + 100);
        layer.removeMeshInstances(half);
        check(layer.meshInstances().size() == 100 && layer.meshInstances().front() == raw[100] &&
            layer.meshInstances().back() == raw[199], "removing a large batch keeps the rest in order");
    }

    // The picker empties its private layer before each prepare without erasing from the list
    // it iterates.
    {
        Layer layer("Pick", 1);
        auto box = std::make_shared<StandardMaterial>();
        std::vector<std::unique_ptr<MeshInstance>> instances;
        std::vector<MeshInstance*> raw;
        for (int i = 0; i < 6; ++i) {
            instances.push_back(std::make_unique<MeshInstance>(static_cast<Mesh*>(nullptr), box.get()));
            raw.push_back(instances.back().get());
        }
        layer.addMeshInstances(raw);
        layer.removeMeshInstances(layer.meshInstances());
        check(layer.meshInstances().empty(), "a layer told to remove its own list is empty");
        layer.addMeshInstances(raw);
        layer.removeMeshInstances({raw[1], raw[4]});
        check(layer.meshInstances().size() == 4 && layer.meshInstances()[1] == raw[2] &&
            layer.meshInstances()[3] == raw[5], "removing some keeps the rest in order");
        layer.clearMeshInstances();
        check(layer.meshInstances().empty(), "and clearing empties it");
    }

    return finish("picker");
}

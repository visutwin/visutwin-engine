// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.11.2026
//
// Cull set reuse (cullVersion.h): every input the sweep or the sort reads is moved in turn, and
// each must re-cull the frame it moves and reuse the frame after. The draw counts show the re-cull
// saw the change, the material switch count that the kept ORDER is the sorted one (created A, B, A,
// drawn A, A, B). VISUTWIN_CULL_CHECK is on throughout.

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "framework/applicationStats.h"
#include "framework/batching/batchGroup.h"
#include "framework/batching/batchManager.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "scene/camera.h"
#include "scene/constants.h"
#include "scene/cullVersion.h"
#include "scene/materials/standardMaterial.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "support/check.h"
#include "support/stubDevice.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    Entity* addEntity(Engine& engine, GraphNode* parent, const std::string& name)
    {
        auto owned = std::make_unique<Entity>();
        Entity* entity = owned.get();
        entity->setEngine(&engine);
        entity->setName(name);
        parent->addChild(std::move(owned));
        return entity;
    }

    RenderComponent* addBox(Engine& engine, GraphNode* parent, const std::string& name, Material* material, float x)
    {
        Entity* box = addEntity(engine, parent, name);
        box->setLocalPosition(x, 0.0f, 0.0f);
        auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
        render->setMaterial(material);
        render->setType("box");
        return render;
    }

    struct Frame
    {
        int forward = 0;
        int materials = 0;
        int reused = 0;
    };

    Frame readFrame(Engine& engine)
    {
        auto& stats = const_cast<ApplicationStats&>(*engine.stats());
        return {stats.drawCalls().forward, stats.frame().materials, stats.frame().cullSetsReused};
    }

    Frame runFrame(Engine& engine)
    {
        engine.update(1.0f / 60.0f);
        engine.render();
        return readFrame(engine);
    }
}

int main()
{
    std::cout << std::unitbuf;
    // Every reused set and draw order is compared with a fresh sweep and sort.
    setenv("VISUTWIN_CULL_CHECK", "1", 1);

    auto device = std::make_shared<StubGraphicsDevice>(StubGraphicsDevice::Options{
        .size = {64, 64}, .cpuBuffers = true, .recordDraws = true, .renderTargets = true});
    auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem>(device);

    Entity* cameraEntity = addEntity(*engine, engine->root(), "Camera");
    cameraEntity->setLocalPosition(0.0f, 0.0f, 12.0f);
    auto* cameraComponent = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());

    auto materialA = std::make_shared<StandardMaterial>();
    auto materialB = std::make_shared<StandardMaterial>();
    // A, B, A in creation order: sorted by material they draw A, A, B, two switches.
    Entity* group = addEntity(*engine, engine->root(), "Group");
    RenderComponent* box0 = addBox(*engine, engine->root(), "Box0", materialA.get(), -2.5f);
    RenderComponent* box1 = addBox(*engine, engine->root(), "Box1", materialB.get(), 0.0f);
    RenderComponent* box2 = addBox(*engine, group, "Box2", materialA.get(), 2.5f);
    std::cout << "a static scene\n";
    engine->start();
    // start() ticked once; a bump makes the next frame the first to sweep this scene.
    CullVersion::bump();
    const Frame first = runFrame(*engine);
    check(first.reused == 0 && first.forward == 3 && first.materials == 2,
        "the first frame sweeps: 3 draws, 2 material switches (A, A, B)");
    const Frame second = runFrame(*engine);
    check(second.reused > 0, "the second frame reuses every (camera, layer) set: " + std::to_string(second.reused));
    check(second.forward == 3 && second.materials == 2,
        "and draws the same 3 draws in the kept sorted order (2 switches, not the 3 of A, B, A)");
    const int steadyReuse = second.reused;
    check(runFrame(*engine).reused == steadyReuse, "a third frame reuses the same sets");

    // Moves one input: the next frame re-culls and draws `forward` draws, the one after reuses.
    // `kept` sets are still reused on the changed frame: those of the layers the change is not in.
    const auto moved = [&](const std::string& what, const int forward, const int kept = 0) {
        const Frame changed = runFrame(*engine);
        check(changed.reused == kept && changed.forward == forward,
            what + ": re-culled (reused " + std::to_string(changed.reused) + "), " + std::to_string(changed.forward) +
            " draws");
        const Frame after = runFrame(*engine);
        check(after.reused == steadyReuse && after.forward == forward,
            what + ": reused again the frame after (" + std::to_string(after.reused) + ")");
    };

    std::cout << "\neach input the sweep or the sort reads\n";
    // A node moving stamps only the layers whose sets read it: here the World layer's one set.
    box0->entity()->setLocalPosition(-3.0f, 0.5f, 0.0f);
    moved("a box moved", 3, steadyReuse - 1);
    group->setLocalPosition(0.0f, 0.0f, -1.0f);
    moved("a box's parent moved", 3, steadyReuse - 1);
    box1->setMaterial(materialA.get());
    moved("a material swapped", 3);
    box1->setMaterial(materialB.get());
    moved("and swapped back", 3);
    materialA->setAlphaMode(AlphaMode::BLEND);
    moved("a material made transparent", 3);
    materialA->setAlphaMode(AlphaMode::OPAQUE);
    moved("and opaque again", 3);

    MeshInstance* mesh1 = box1->meshInstances().at(0);
    mesh1->setMask(0u);
    moved("an instance mask that the camera rejects", 2);
    mesh1->setMask(MASK_AFFECT_DYNAMIC);
    moved("and accepts again", 3);
    mesh1->setVisible(false);
    moved("an instance hidden", 2);
    mesh1->setVisible(true);
    moved("and shown", 3);
    mesh1->mesh()->setAabb(BoundingBox(Vector3(0.0f, 0.0f, 0.0f), Vector3(0.75f, 0.75f, 0.75f)));
    moved("a mesh's bounds", 3);

    // A write of the value already held is no change (the HUD writes every frame).
    mesh1->mesh()->setAabb(BoundingBox(Vector3(0.0f, 0.0f, 0.0f), Vector3(0.75f, 0.75f, 0.75f)));
    mesh1->setVisible(true);
    mesh1->setMask(MASK_AFFECT_DYNAMIC);
    box1->setMaterial(materialB.get());
    box1->setLayers({LAYERID_WORLD});
    materialA->setTransparent(false);
    check(runFrame(*engine).reused == steadyReuse, "unchanged writes of the bounds, visibility, mask, material, layers "
        "and transparency keep the sets reused");

    box1->setLayers({LAYERID_UI});
    moved("a component moved to another layer", 2);
    box1->setLayers({LAYERID_WORLD});
    moved("and back", 3);
    box1->entity()->setEnabled(false);
    moved("an entity disabled", 2);
    box1->entity()->setEnabled(true);
    moved("and enabled", 3);
    group->setEnabled(false);
    moved("a parent disabled", 2);
    group->setEnabled(true);
    moved("and enabled", 3);

    RenderComponent* box3 = addBox(*engine, engine->root(), "Box3", materialB.get(), 5.0f);
    moved("an instance added", 4);
    Entity* box3Entity = box3->entity();

    // Culled in every sweep so far, it must still stamp its layer when it moves into view.
    box3Entity->setLocalPosition(500.0f, 0.0f, 0.0f);
    moved("a box moved out of view", 3, steadyReuse - 1);
    box3Entity->setLocalPosition(5.0f, 0.0f, 0.0f);
    moved("and back into view", 4, steadyReuse - 1);
    // On another layer (which this camera's frame does not draw a box of) its moves stamp
    // that layer too, and still the one it left.
    box3->setLayers({LAYERID_UI});
    moved("a box put on another layer", 3);
    box3Entity->setLocalPosition(500.0f, 0.0f, 0.0f);
    moved("moved there", 3, steadyReuse - 2);
    box3->setLayers({LAYERID_WORLD});
    moved("and put back", 3);
    box3Entity->setLocalPosition(5.0f, 0.0f, 0.0f);
    moved("then moved into view", 4, steadyReuse - 2);
    box3Entity->destroy();
    engine->root()->removeChild(box3Entity).reset();
    moved("and destroyed", 3);

    std::cout << "\nthe camera\n";
    cameraEntity->setLocalPosition(0.0f, 1.0f, 12.0f);
    moved("the camera moved", 3);
    cameraComponent->camera()->setCullingMask(0u);
    moved("the camera's culling mask rejects everything", 0);
    cameraComponent->camera()->setCullingMask(0xFFFFFFFFu);
    moved("and accepts again", 3);

    std::cout << "\na batch\n";
    constexpr int kGroup = 7;
    engine->batcher()->addGroup(BatchGroup(kGroup, "boxes"));
    box0->setBatchGroupId(kGroup);
    box2->setBatchGroupId(kGroup);
    engine->batcher()->prepare(engine->scene().get());
    // The two sources are hidden and the batch is the layer's own instance: 2 draws.
    moved("two boxes batched", 2);
    box0->setBatchGroupId(-1);
    engine->batcher()->updateAll();
    moved("one source leaving its group", 3);

    std::cout << "\nthe layer stamps\n";
    {
        const uint64_t world = CullVersion::forLayer(LAYERID_WORLD);
        const uint64_t ui = CullVersion::forLayer(LAYERID_UI);
        const uint64_t all = CullVersion::current();
        CullVersion::bumpLayers(CullVersion::layerBit(LAYERID_UI));
        check(CullVersion::forLayer(LAYERID_WORLD) == world && CullVersion::forLayer(LAYERID_UI) != ui &&
            CullVersion::current() != all, "a bump naming one layer moves its stamp and the global one, not another's");
        const uint64_t uiAfter = CullVersion::forLayer(LAYERID_UI);
        CullVersion::bumpLayers(0);
        check(CullVersion::forLayer(LAYERID_WORLD) != world && CullVersion::forLayer(LAYERID_UI) != uiAfter,
            "a bump naming none moves every layer's");
        // A node no sweep has read a mesh instance through stamps every layer.
        Entity* loose = addEntity(*engine, engine->root(), "Loose");
        MeshInstance unlisted(static_cast<Mesh*>(nullptr), materialA.get(), loose);
        (void)loose->worldTransform();   // a node already dirty stamps nothing more
        const uint64_t before = CullVersion::forLayer(LAYERID_WORLD);
        loose->setLocalPosition(1.0f, 0.0f, 0.0f);
        check(CullVersion::forLayer(LAYERID_WORLD) != before,
            "a mesh instance's node no sweep has visited moves every layer's stamp");
    }
    runFrame(*engine);
    runFrame(*engine);

    std::cout << "\nthe layers' cull lists\n";
    {
        // The check compares every set culled from a list with a sweep of the scene, so each
        // frame here also tests the list against it.
        const int drawn = runFrame(*engine).forward;
        const uint64_t structure = CullVersion::structure();
        box1->entity()->setLocalPosition(5000.0f, 0.0f, 0.0f);
        check(runFrame(*engine).forward == drawn - 1 && CullVersion::structure() == structure,
            "a box moved out of the frustum is dropped from bounds refreshed in place");
        box1->entity()->setLocalPosition(0.0f, 0.0f, 0.0f);
        check(runFrame(*engine).forward == drawn, "and drawn again when it moves back");
        group->setLocalPosition(5000.0f, 0.0f, 0.0f);
        check(runFrame(*engine).forward == drawn - 1, "a box whose parent moved out is dropped");
        group->setLocalPosition(0.0f, 0.0f, 0.0f);
        check(runFrame(*engine).forward == drawn, "and drawn again when the parent moves back");

        // A frame with no change between two changes, so each is culled from a rebuilt list.
        const auto rebuilt = [&](const std::string& what, const int forward) {
            const uint64_t builds = engine->renderer()->cullListBuilds();
            const Frame frame = runFrame(*engine);
            check(frame.forward == forward && engine->renderer()->cullListBuilds() > builds, what);
            runFrame(*engine);
        };
        RenderComponent* fixed = addBox(*engine, engine->root(), "Fixed", materialB.get(), 0.0f);
        rebuilt("a box added is in the rebuilt list", drawn + 1);
        MeshInstance* fixedInstance = fixed->meshInstances().front();
        fixedInstance->setCustomAabb(BoundingBox(Vector3(5000.0f, 0.0f, 0.0f), Vector3(0.5f, 0.5f, 0.5f)));
        rebuilt("world bounds set out of the frustum drop it", drawn);
        fixed->entity()->setLocalPosition(1.0f, 0.0f, 0.0f);
        check(runFrame(*engine).forward == drawn, "and its node moving does not replace them");
        fixedInstance->setCustomAabb(BoundingBox(Vector3(0.0f, 0.0f, 0.0f), Vector3(0.5f, 0.5f, 0.5f)));
        rebuilt("world bounds set back in the frustum draw it", drawn + 1);
        fixedInstance->setCull(false);
        fixedInstance->setCustomAabb(BoundingBox(Vector3(5000.0f, 0.0f, 0.0f), Vector3(0.5f, 0.5f, 0.5f)));
        rebuilt("an instance not culled is drawn whatever its bounds", drawn + 1);
        fixedInstance->setMask(0u);
        rebuilt("a mask the camera does not draw drops it", drawn);
        fixedInstance->setMask(0xFFFFFFFFu);
        fixedInstance->setVisible(false);
        rebuilt("a hidden instance is not listed", drawn);
        fixedInstance->setVisible(true);
        rebuilt("and is listed again when shown", drawn + 1);

        // A change on every frame: the layer is swept rather than its list rebuilt for one cull.
        uint64_t builds = 0;
        bool drawnRight = true;
        for (int i = 0; i < 5; ++i) {
            fixedInstance->setMask(i % 2 == 0 ? 0u : 0xFFFFFFFFu);
            drawnRight = drawnRight && runFrame(*engine).forward == (i % 2 == 0 ? drawn : drawn + 1);
            if (i == 0) {
                builds = engine->renderer()->cullListBuilds();   // the first change still rebuilds
            }
        }
        check(drawnRight && engine->renderer()->cullListBuilds() == builds,
            "a change on every frame is drawn right with no list rebuilt after the first");
        runFrame(*engine);
        box1->entity()->setLocalPosition(5000.0f, 0.0f, 0.0f);
        check(runFrame(*engine).forward == drawn - 1 && engine->renderer()->cullListBuilds() > builds,
            "and the lists are rebuilt once a frame leaves the scene's structure alone");
        box1->entity()->setLocalPosition(0.0f, 0.0f, 0.0f);
        runFrame(*engine);
    }

    std::cout << "\nthe in-process check\n";
    check(engine->renderer()->cullCheckMismatches() == 0,
        "VISUTWIN_CULL_CHECK found no set or order that a fresh sweep or sort disagrees with");

    return finish("cull-set-reuse");
}

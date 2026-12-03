// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
// Saved scenes (framework/serialization/sceneFile.h) on the null device: entity references follow
// the loaded entities, one naming an entity that was not saved is dropped with a warning, a fresh
// component's values are not written, and a document that is not a scene this engine reads
// changes nothing. The C API test (capi-scene) covers materials, meshes, images and models.

#include <iostream>
#include <map>
#include <memory>

#include <nlohmann/json.hpp>

#include "framework/components/light/lightComponent.h"
#include "framework/components/light/lightComponentSystem.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "framework/properties/propertyTable.h"
#include "framework/serialization/sceneFile.h"
#include "platform/graphics/null/nullGraphicsDevice.h"
#include "support/check.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    // An application's own type with a reference to another entity, as a script's settings would be.
    struct Follow
    {
        EntityId target{};
    };

    std::map<const Entity*, Follow>& follows()
    {
        static std::map<const Entity*, Follow> table;
        return table;
    }

    void registerFollow()
    {
        PropertyRegistry::instance()
            .registerType<Follow>("follow", "A test type naming another entity.",
                [](Entity& entity) { return &follows()[&entity]; })
            .property("target", [](const Follow& f) { return f.target; },
                [](Follow& f, const EntityId value) { f.target = value; });
    }

    Entity* child(Entity* parent, const std::string& name)
    {
        for (const auto& node : parent->children()) {
            if (auto* entity = dynamic_cast<Entity*>(node.get()); entity && entity->name() == name) {
                return entity;
            }
        }
        return nullptr;
    }
}

int main()
{
    std::cout << std::unitbuf;
    registerFollow();
    auto device = std::make_shared<NullGraphicsDevice>(64, 64);
    auto engine = makeTestEngine<LightComponentSystem>(device);

    Entity* group = addTo(engine->root(), newEntity(engine.get(), "Group"));
    Entity* leader = addTo(group, newEntity(engine.get(), "Leader"));
    Entity* chaser = addTo(group, newEntity(engine.get(), "Chaser"));
    Entity* stray = addTo(group, newEntity(engine.get(), "Stray"));
    Entity* outside = addTo(engine->root(), newEntity(engine.get(), "Outside"));
    auto* lamp = static_cast<LightComponent*>(leader->addComponent<LightComponent>());
    lamp->setIntensity(3.0f);
    follows()[chaser].target = leader->id();
    follows()[stray].target = outside->id();

    // ---- What is written ----
    std::vector<std::string> warnings;
    SceneSaveOptions saveOptions;
    saveOptions.root = group;
    saveOptions.sceneSettings = false;
    const std::string document = saveScene(*engine, saveOptions, &warnings);
    const auto json = nlohmann::json::parse(document);
    check(warnings.empty(), "the group saves with no warning");
    check(json["format"] == "visutwin-scene" && json["version"] == 1 && json["entities"].size() == 3 &&
        !json.contains("scene"), "its three entities, without the scene's settings");
    const auto& leaderJson = json["entities"][0];
    check(leaderJson["properties"].value("light.intensity", "") == "3" &&
        !leaderJson["properties"].contains("light.range") && !leaderJson["properties"].contains("node.position") &&
        leaderJson["components"] == nlohmann::json::array({"light"}),
        "a light writes its changed intensity and not what a fresh one has");
    check(json["entities"][1]["properties"].value("follow.target", "") == std::to_string(leader->id().value),
        "a reference is written as the saved entity's id");

    // ---- Loaded beside the original ----
    Entity* copy = addTo(engine->root(), newEntity(engine.get(), "Copy"));
    SceneLoadOptions loadOptions;
    loadOptions.parent = copy;
    loadOptions.sceneSettings = false;
    const SceneLoadResult result = loadScene(*engine, document, loadOptions);
    check(result.ok && result.entities.size() == 3, "it loads three entities");
    Entity* newLeader = child(copy, "Leader");
    Entity* newChaser = child(copy, "Chaser");
    Entity* newStray = child(copy, "Stray");
    check(newLeader && newChaser && newStray && newLeader != leader, "below the parent it was given");
    auto* newLamp = newLeader ? newLeader->findComponent<LightComponent>() : nullptr;
    check(newLamp && newLamp->intensity() == 3.0f, "the light comes back with its intensity");
    check(newChaser && newLeader && follows()[newChaser].target == newLeader->id(),
        "a reference names the NEW entity, not the saved one");
    check(newStray && follows()[newStray].target == EntityId{} && result.warnings.size() == 1,
        "a reference to an entity that was not saved is dropped, with one warning");

    // ---- Documents it refuses ----
    const size_t before = copy->children().size();
    check(!loadScene(*engine, "not json", loadOptions).ok, "text that is not JSON is refused");
    check(!loadScene(*engine, R"({"format":"other","version":1,"entities":[]})", loadOptions).ok,
        "another format is refused");
    const SceneLoadResult newer = loadScene(*engine, R"({"format":"visutwin-scene","version":99,"entities":[{}]})",
        loadOptions);
    check(!newer.ok && !newer.error.empty(), "a newer version is refused, saying why");
    check(copy->children().size() == before, "and none of them adds anything");
    const SceneLoadResult odd = loadScene(*engine,
        R"({"format":"visutwin-scene","version":1,"entities":[{"properties":{"node.name":"Odd","node.scale":"big",)"
        R"("light.nonsense":"1"}, "components":["light"], "meshes":[4]}]})", loadOptions);
    Entity* oddEntity = child(copy, "Odd");
    check(odd.ok && oddEntity && odd.warnings.size() == 2, "unreadable values and unknown names are warnings, not failures");

    engine->destroy();
    return finish("scene-file");
}

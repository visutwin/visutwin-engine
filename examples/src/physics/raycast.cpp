// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Port of upstream physics/raycast.
//
// Two rows of static shapes crossed by bobbing rays: the top one uses raycastFirst and paints the
// nearest hit red, the bottom one raycastAll and paints every hit, with a normal line at each. The
// raycasts go through a real PhysicsWorld (Jolt), not the CPU fallback.
//
// DEVIATION: setFontSize takes an int, so upstream's 0.5 is font size 64 on an entity scaled by
// 0.5 / 64.
//
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "framework/components/collision/collisionComponent.h"
#include "framework/components/collision/collisionComponentSystem.h"
#include "framework/components/element/elementComponent.h"
#include "framework/components/element/elementComponentSystem.h"
#include "framework/components/rigidbody/rigidBodyComponent.h"
#include "framework/components/rigidbody/rigidBodyComponentSystem.h"
#include "framework/extras/wireRenderer.h"
#include "framework/input/elementInput.h"
#include "framework/physics/jolt/joltPhysicsWorld.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

namespace
{
    constexpr float kNormalLength = 0.3f;
}

class RaycastExample final: public ExampleApp
{
public:
    RaycastExample(): ExampleApp({}) {}

protected:
    void configure(AppOptions& options) override
    {
        options.registerComponentSystem<CollisionComponentSystem>();
        options.registerComponentSystem<RigidBodyComponentSystem>();
        registerUi(options, {.screen = false});
        options.physicsWorld = createJoltPhysicsWorld();

    }

    bool create() override
    {
        scene()->setAmbientLight(0.2f, 0.2f, 0.2f);

        _red = createMaterial(Color(1.0f, 0.0f, 0.0f, 1.0f));
        _green = createMaterial(Color(0.0f, 1.0f, 0.0f, 1.0f));

        createDirectionalLight(Vector3(45.0f, 30.0f, 0.0f));

        auto* camera = createCamera(Vector3(5.0f, 0.0f, 15.0f));
        if (auto* comp = camera->findComponent<CameraComponent>();
            comp != nullptr && comp->camera() != nullptr) {
            comp->camera()->setClearColor(Color(0.5f, 0.5f, 0.8f, 1.0f));
        }

        const std::vector<std::string> types = {"box", "capsule", "cone", "cylinder", "sphere"};
        for (size_t idx = 0; idx < types.size(); ++idx) {
            createPhysicalShape(types[idx], static_cast<float>(idx) * 2.0f + 1.0f, 2.0f, 0.0f);
        }
        for (size_t idx = 0; idx < types.size(); ++idx) {
            createPhysicalShape(types[idx], static_cast<float>(idx) * 2.0f + 1.0f, -2.0f, 0.0f);
        }

        _rigidbodySystem = dynamic_cast<RigidBodyComponentSystem*>(
            engine()->systems()->getById("rigidbody"));
        if (!_rigidbodySystem) {
            spdlog::error("RigidBodyComponentSystem not available");
            return false;
        }

        _wire.emplace(scene().get());

        _font = std::make_unique<Asset>("label-font", AssetType::FONT, assetPath("fonts/roboto-regular.json"));
        createText("raycastFirst", 0.5f, 3.75f, 0.0f, 0.0f);
        createText("raycastAll", 0.5f, -0.25f, 0.0f, 0.0f);

        return true;
    }

    void update(const float dt) override
    {
        _time += dt;

        for (auto* render : _renders) {
            render->setMaterial(_green.get());
        }

        const Color white(1.0f, 1.0f, 1.0f, 1.0f);

        float y = 2.0f + 1.2f * std::sin(_time);
        Vector3 start(0.0f, y, 0.0f);
        Vector3 end(10.0f, y, 0.0f);

        _wire->setColor(white);
        _wire->line(start, end);

        if (const auto result = _rigidbodySystem->raycastFirst(start, end); result.has_value()) {
            onHit(*result);
        }

        y = -2.0f + 1.2f * std::sin(_time);
        start = Vector3(0.0f, y, 0.0f);
        end = Vector3(10.0f, y, 0.0f);

        _wire->setColor(white);
        _wire->line(start, end);

        for (const auto& result : _rigidbodySystem->raycastAll(start, end)) {
            onHit(result);
        }
    }

private:
    static std::shared_ptr<StandardMaterial> createMaterial(const Color& color)
    {
        auto material = std::make_shared<StandardMaterial>();
        material->setDiffuse(color);
        return material;
    }

    void createPhysicalShape(const std::string& type, const float x, const float y, const float z)
    {
        // Positioned before the static body exists: static bodies are never moved after creation.
        auto* entity = createPrimitive(type.c_str(), _green.get(), Vector3(x, y, z));
        if (auto* render = entity->findComponent<RenderComponent>()) {
            _renders.push_back(render);
        }

        if (auto* body = static_cast<RigidBodyComponent*>(entity->addComponent<RigidBodyComponent>())) {
            body->setType(RigidBodyType::Static);
        }

        if (auto* collision = static_cast<CollisionComponent*>(entity->addComponent<CollisionComponent>())) {
            collision->setType(type);
            collision->setHeight(type == "capsule" ? 2.0f : 1.0f);
        }
    }

    void onHit(const RaycastResult& result)
    {
        if (auto* render = result.entity ? result.entity->findComponent<RenderComponent>() : nullptr) {
            render->setMaterial(_red.get());
        }

        _wire->setColor(Color(0.0f, 0.0f, 1.0f, 1.0f));
        _wire->line(result.point, result.point + result.normal * kNormalLength);
    }

    void createText(const std::string& message, const float x, const float y, const float z, const float rot)
    {
        constexpr int kFontSize = 64;
        constexpr float kFontSizeWorld = 0.5f;
        const float scale = kFontSizeWorld / static_cast<float>(kFontSize);

        FontResource* fontResource = _font->resourceAs<FontResource>();
        if (!fontResource) {
            spdlog::warn("roboto-regular.json failed to load; the labels will be missing");
            return;
        }

        auto* text = new Entity();
        text->setEngine(engine());
        if (auto* element = static_cast<ElementComponent*>(text->addComponent<ElementComponent>())) {
            element->setType(ElementType::Text);
            element->setAnchor(Vector4(0.5f, 0.5f, 0.5f, 0.5f));
            element->setFontResource(fontResource);
            element->setFontSize(kFontSize);
            // A single line is centred on the pivot's y only when height == fontSize.
            element->setHeight(static_cast<float>(kFontSize));
            element->setWidth(static_cast<float>(kFontSize) * 16.0f);
            element->setPivot(Vector2(0.0f, 0.5f));
            // Upstream's element sizes itself to the text, starting it at the entity; this box is wider, and
            // left alignment puts the text at the same place.
            element->setHorizontalAlign(ElementHorizontalAlign::Left);
            element->setText(message);
        }
        text->setLocalPosition(x, y, z);
        text->setLocalEulerAngles(0.0f, 0.0f, rot);
        text->setLocalScale(scale, scale, scale);
        root()->addChild(text);
    }

    std::unique_ptr<Asset> _font;

    std::shared_ptr<StandardMaterial> _red;
    std::shared_ptr<StandardMaterial> _green;
    std::vector<RenderComponent*> _renders;

    std::optional<WireRenderer> _wire;

    RigidBodyComponentSystem* _rigidbodySystem = nullptr;
    float _time = 0.0f;
};

VISUTWIN_EXAMPLE_MAIN(RaycastExample)

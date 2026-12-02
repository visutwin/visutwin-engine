// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2026
//
// Port of upstream physics/falling-shapes.
//
// Forty dynamic shapes dropped onto a floor, active bodies drawn red and sleeping ones grey. The
// engine owns no simulation: configure() supplies a PhysicsWorld through AppOptions.
//
// DEVIATION: upstream's torus.glb has no stated licence, so the torus is generated at its size. Its
// dynamic `mesh` collision is simulated as the mesh's convex hull.
//
// A reproduced upstream quirk: upstream reports its STATIC floor as active (red); Jolt's never is, so
// the example counts a static body as active itself.
//
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "extras/script/cameraControls.h"
#include "exampleApp.h"
#include "framework/components/collision/collisionComponent.h"
#include "framework/components/collision/collisionComponentSystem.h"
#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/rigidbody/rigidBodyComponent.h"
#include "framework/components/rigidbody/rigidBodyComponentSystem.h"
#include "framework/physics/jolt/joltPhysicsWorld.h"
#include "scene/constants.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

class FallingShapesExample final: public ExampleApp
{
public:
    FallingShapesExample(): ExampleApp({}) {}

protected:
    void configure(AppOptions& options) override
    {
        options.registerComponentSystem<CollisionComponentSystem>();
        options.registerComponentSystem<RigidBodyComponentSystem>();
        options.physicsWorld = createJoltPhysicsWorld();
    }

    bool create() override
    {
        scene()->setAmbientLight(0.2f, 0.2f, 0.2f);

        _red = material(Color(1.0f, 0.3f, 0.3f, 1.0f));
        _gray = material(Color(0.7f, 0.7f, 0.7f, 1.0f));

        {
            Entity* floor = createPrimitive("box", _gray.get(), Vector3(0.0f, 0.0f, 0.0f),
                Vector3(10.0f, 1.0f, 10.0f));
            auto* collision = static_cast<CollisionComponent*>(
                floor->addComponent<CollisionComponent>());
            collision->setType("box");
            collision->setHalfExtents(Vector3(5.0f, 0.5f, 5.0f));
            auto* body = static_cast<RigidBodyComponent*>(
                floor->addComponent<RigidBodyComponent>());
            body->setType(RigidBodyType::Static);
            body->setRestitution(0.5f);
            _bodies.push_back(body);
        }

        auto* light = createDirectionalLight(Vector3(45.0f, 30.0f, 0.0f),
            Color(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, true);
        if (auto* lightComp = light->findComponent<LightComponent>()) {
            lightComp->setShadowBias(0.2f);
            lightComp->setShadowDistance(25.0f);
            lightComp->setShadowNormalBias(0.05f);
            lightComp->setShadowResolution(2048);
        }

        auto* camera = createCamera(Vector3(0.0f, 10.0f, 15.0f));
        if (auto* comp = camera->findComponent<CameraComponent>();
            comp != nullptr && comp->camera() != nullptr) {
            comp->camera()->setFarClip(50.0f);
            comp->camera()->setClearColor(Color(0.5f, 0.5f, 0.8f, 1.0f));
        }
        auto* controls = addOrbitControls(camera, Vector3(0.0f, 2.0f, 0.0f));
        controls->setOrbitDistance(18.0f);
        controls->storeResetState();

        spdlog::info("Dropping {} shapes, one every {:.1f} s", _remaining, kInterval);
        return true;
    }

    void update(const float dt) override
    {
        if (_remaining > 0) {
            _timer -= dt;
            if (_timer <= 0.0f) {
                _timer = kInterval;
                --_remaining;
                spawn();
            }
        }

        for (auto* body : _bodies) {
            auto* render = body->entity()->findComponent<RenderComponent>();
            if (!render || render->meshInstances().empty()) {
                continue;
            }
            const bool active = body->type() == RigidBodyType::Static || body->isActive();
            render->meshInstances()[0]->setMaterial(active ? _red : _gray);
        }
    }

private:
    static constexpr float kInterval = 0.2f;

    // A random spin per axis, given before the body exists and applied when it is created.
    void spin(RigidBodyComponent* body)
    {
        std::uniform_real_distribution<float> rate(-5.0f, 5.0f);
        body->setAngularVelocity(Vector3(rate(_rng), rate(_rng), rate(_rng)));
        _bodies.push_back(body);
    }

    std::shared_ptr<StandardMaterial> material(const Color& color)
    {
        auto m = std::make_shared<StandardMaterial>();
        m->setDiffuse(color);
        _materials.push_back(m);
        return m;
    }

    void spawn()
    {
        std::uniform_real_distribution<float> offset(-1.0f, 1.0f);
        std::uniform_int_distribution<int> pick(0, 4);
        const Vector3 position(offset(_rng), 10.0f, offset(_rng));

        if (const int which = pick(_rng); which == 4) {
            spawnTorus(position);
            return;
        }
        spawnPrimitive(position);
    }

    // A torus mesh with a `mesh` collision volume built from its render meshes.
    void spawnTorus(const Vector3& position)
    {
        if (!_torusMesh) {
            _torusMesh = createMeshFromGeometry(device(), createTorusGeometry(0.25f, 1.0f, 360.0f, 30, 20));
        }
        auto* entity = new Entity();
        entity->setEngine(engine());
        entity->setLocalPosition(position);
        auto* render = static_cast<RenderComponent*>(entity->addComponent<RenderComponent>());
        auto meshInstance = std::make_unique<MeshInstance>(_torusMesh, _red, entity);
        meshInstance->setCastShadows(true);
        render->setCastShadows(true);
        render->addMeshInstance(std::move(meshInstance));
        root()->addChild(entity);

        auto* collision = static_cast<CollisionComponent*>(entity->addComponent<CollisionComponent>());
        collision->setType("mesh");
        collision->setRender({_torusMesh});

        auto* body = static_cast<RigidBodyComponent*>(entity->addComponent<RigidBodyComponent>());
        body->setType(RigidBodyType::Dynamic);
        body->setMass(50.0f);
        body->setRestitution(0.5f);
        spin(body);
    }

    void spawnPrimitive(const Vector3& position)
    {
        std::uniform_int_distribution<int> pick(0, 3);

        const char* shapes[] = {"box", "sphere", "capsule", "cylinder"};
        const int which = pick(_rng);
        const char* shape = shapes[which];

        Vector3 scale(1.0f, 1.0f, 1.0f);
        if (which == 2) {          // capsule: radius 0.5, height 2
            scale = Vector3(1.0f, 2.0f, 1.0f);
        } else if (which == 3) {   // cylinder: radius 0.5, height 1
            scale = Vector3(1.0f, 1.0f, 1.0f);
        }

        Entity* entity = createPrimitive(shape, _red.get(), position, scale);
        auto* collision = static_cast<CollisionComponent*>(
            entity->addComponent<CollisionComponent>());
        collision->setType(shape);
        collision->setHalfExtents(Vector3(0.5f, 0.5f, 0.5f));
        collision->setRadius(0.5f);
        collision->setHeight(which == 2 ? 2.0f : 1.0f);

        auto* body = static_cast<RigidBodyComponent*>(
            entity->addComponent<RigidBodyComponent>());
        body->setType(RigidBodyType::Dynamic);
        body->setMass(50.0f);
        body->setRestitution(0.5f);
        spin(body);
    }

    std::vector<std::shared_ptr<StandardMaterial>> _materials;
    std::vector<RigidBodyComponent*> _bodies;
    std::shared_ptr<StandardMaterial> _red, _gray;
    std::shared_ptr<Mesh> _torusMesh;
    std::mt19937 _rng{20260905};
    float _timer = 0.0f;
    int _remaining = 40;
};

VISUTWIN_EXAMPLE_MAIN(FallingShapesExample)

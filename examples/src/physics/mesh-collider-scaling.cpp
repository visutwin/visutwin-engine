// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream physics/mesh-collider-scaling.
//
// Four static tori with `mesh` collisions built from ONE shared torus mesh, each taking its entity's
// scale; the fourth pulses in size. Spheres dropped over a ring rest on it, over the hole fall
// through, at every scale.
//
// DEVIATIONS:
// - upstream's torus.glb is not shipped, so the torus is generated at its size and tessellation, with
//   the glTF default material it gets.
// - a static body does not follow its entity, so the pulsing torus's body is rebuilt explicitly after
//   each scale change (upstream rebuilds it automatically).
// - the sphere template is a disabled child of the root, where upstream keeps it out of the hierarchy.
//
#include <cmath>
#include <memory>
#include <numbers>
#include <random>
#include <utility>
#include <vector>

#include "exampleApp.h"
#include "framework/components/collision/collisionComponent.h"
#include "framework/components/collision/collisionComponentSystem.h"
#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/rigidbody/rigidBodyComponent.h"
#include "framework/components/rigidbody/rigidBodyComponentSystem.h"
#include "framework/physics/jolt/joltPhysicsWorld.h"
#include "framework/physics/physicsWorld.h"
#include "scene/constants.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"

using namespace visutwin::canvas;

class MeshColliderScalingExample final: public ExampleApp
{
public:
    MeshColliderScalingExample(): ExampleApp({}) {}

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

        if (PhysicsWorld* world = engine()->physicsWorld()) {
            world->setGravity(Vector3(0.0f, -9.81f, 0.0f));
        }

        Entity* floor = createPrimitive("box", createMaterial(Color(0.7f, 0.7f, 0.7f, 1.0f)),
            Vector3(0.0f, -0.5f, 0.0f), Vector3(24.0f, 1.0f, 12.0f));
        auto* floorBody = static_cast<RigidBodyComponent*>(floor->addComponent<RigidBodyComponent>());
        floorBody->setType(RigidBodyType::Static);
        floorBody->setRestitution(0.5f);
        auto* floorCollision = static_cast<CollisionComponent*>(floor->addComponent<CollisionComponent>());
        floorCollision->setType("box");
        floorCollision->setHalfExtents(Vector3(12.0f, 0.5f, 6.0f));

        auto* light = createDirectionalLight(Vector3(45.0f, 30.0f, 0.0f),
            Color(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, true);
        if (auto* lightComponent = light->findComponent<LightComponent>()) {
            lightComponent->setShadowBias(0.2f);
            lightComponent->setShadowDistance(40.0f);
            lightComponent->setShadowNormalBias(0.05f);
            lightComponent->setShadowResolution(2048);
        }

        auto* camera = createCamera(Vector3(0.0f, 9.0f, 14.0f));
        if (auto* cameraComponent = camera->findComponent<CameraComponent>();
            cameraComponent && cameraComponent->camera()) {
            cameraComponent->camera()->setClearColor(Color(0.5f, 0.5f, 0.8f, 1.0f));
            cameraComponent->camera()->setFarClip(100.0f);
        }
        camera->lookAt(0.0f, 0.5f, 0.0f);

        // One torus mesh for every collider below, lying flat; each collider applies its entity scale.
        _torusMesh = createMeshFromGeometry(device(), createTorusGeometry(0.25f, 1.0f, 360.0f, 48, 12));
        _torusMaterial = std::make_shared<StandardMaterial>();
        _torusMaterial->setDiffuse(Color(1.0f, 1.0f, 1.0f, 1.0f));
        _torusMaterial->setUseMetalness(true);
        _torusMaterial->setMetalness(1.0f);
        _torusMaterial->setGloss(0.0f);

        _tori = {createTorus(-6.0f, 0.5f), createTorus(-2.0f, 1.0f), createTorus(2.0f, 1.5f)};

        _pulsing = createTorus(6.0f, 1.0f);
        _tori.push_back(_pulsing);

        _sphereTemplate = createPrimitive("sphere", createMaterial(Color(1.0f, 0.3f, 0.3f, 1.0f)),
            Vector3(0.0f, 0.0f, 0.0f), Vector3(0.4f, 0.4f, 0.4f));
        auto* sphereBody = static_cast<RigidBodyComponent*>(_sphereTemplate->addComponent<RigidBodyComponent>());
        sphereBody->setType(RigidBodyType::Dynamic);
        sphereBody->setMass(1.0f);
        sphereBody->setRestitution(0.4f);
        auto* sphereCollision = static_cast<CollisionComponent*>(_sphereTemplate->addComponent<CollisionComponent>());
        sphereCollision->setType("sphere");
        sphereCollision->setRadius(0.2f);
        _sphereTemplate->setEnabled(false);

        return true;
    }

    void update(const float dt) override
    {
        _time += dt;

        // Pulse the fourth torus, keeping it on the floor; its static body is rebuilt from the new scale.
        const float scale = 1.0f + 0.5f * std::sin(_time);
        _pulsing->setLocalScale(scale, scale, scale);
        _pulsing->setLocalPosition(6.0f, 0.25f * scale, 0.0f);
        if (auto* body = _pulsing->findComponent<RigidBodyComponent>()) {
            body->rebuildBody();
        }

        _spawnTimer -= dt;
        if (_spawned < 100 && _spawnTimer <= 0.0f) {
            _spawnTimer = 0.25f;
            ++_spawned;

            std::uniform_int_distribution<size_t> pick(0, _tori.size() - 1);
            std::uniform_real_distribution<float> distance(0.5f, 1.2f);
            std::uniform_real_distribution<float> turn(0.0f, 2.0f * std::numbers::pi_v<float>);

            Entity* torus = _tori[pick(_rng)];
            const Vector3 position = torus->position();
            const float radius = torus->localScale().getX() * distance(_rng);
            const float angle = turn(_rng);

            Entity* sphere = _sphereTemplate->clone();
            sphere->setEnabled(true);
            root()->addChild(sphere);
            if (auto* body = sphere->findComponent<RigidBodyComponent>()) {
                body->teleport(Vector3(position.getX() + std::cos(angle) * radius, 6.0f,
                    position.getZ() + std::sin(angle) * radius));
            }
        }
    }

private:
    Material* createMaterial(const Color& color)
    {
        auto material = std::make_shared<StandardMaterial>();
        material->setDiffuse(color);
        _materials.push_back(material);
        return material.get();
    }

    /// A static torus with a mesh collider that follows the entity scale.
    Entity* createTorus(const float x, const float scale)
    {
        auto* torus = new Entity();
        torus->setEngine(engine());
        auto* render = static_cast<RenderComponent*>(torus->addComponent<RenderComponent>());
        auto meshInstance = std::make_unique<MeshInstance>(_torusMesh, _torusMaterial, torus);
        meshInstance->setCastShadows(true);
        render->setCastShadows(true);
        render->addMeshInstance(std::move(meshInstance));
        torus->setLocalScale(scale, scale, scale);
        torus->setLocalPosition(x, 0.25f * scale, 0.0f);

        auto* body = static_cast<RigidBodyComponent*>(torus->addComponent<RigidBodyComponent>());
        body->setType(RigidBodyType::Static);
        body->setRestitution(0.4f);
        auto* collision = static_cast<CollisionComponent*>(torus->addComponent<CollisionComponent>());
        collision->setType("mesh");
        collision->setRender({_torusMesh});

        root()->addChild(torus);
        return torus;
    }

    std::vector<std::shared_ptr<StandardMaterial>> _materials;
    std::shared_ptr<StandardMaterial> _torusMaterial;
    std::shared_ptr<Mesh> _torusMesh;
    std::vector<Entity*> _tori;
    Entity* _pulsing = nullptr;
    Entity* _sphereTemplate = nullptr;
    std::mt19937 _rng{20261013};
    float _time = 0.0f;
    float _spawnTimer = 0.0f;
    int _spawned = 0;
};

VISUTWIN_EXAMPLE_MAIN(MeshColliderScalingExample)

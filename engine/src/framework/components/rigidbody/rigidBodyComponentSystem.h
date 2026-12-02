// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
#pragma once

#include <optional>
#include <vector>

#include "core/math/vector3.h"
#include "framework/components/componentSystem.h"
#include "rigidBodyComponent.h"
#include "rigidBodyComponentData.h"

namespace visutwin::canvas
{
    class PhysicsWorld;
    struct RaycastResult
    {
        Entity* entity = nullptr;
        CollisionComponent* collision = nullptr;
        RigidBodyComponent* rigidbody = nullptr;
        Vector3 point = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 normal = Vector3(0.0f, 1.0f, 0.0f);
        float hitFraction = 0.0f;
    };

    /**
     * Steps `AppOptions::physicsWorld` on the engine's FIXED update (a frame-delta step is
     * frame-rate dependent and tunnels on long frames), then writes body transforms back. With no
     * world it still answers raycasts from a CPU sweep over collision bounds.
     */
    class RigidBodyComponentSystem : public ComponentSystem<RigidBodyComponent, RigidBodyComponentData>
    {
    public:
        explicit RigidBodyComponentSystem(Engine* engine);
        ~RigidBodyComponentSystem() override;

        /// Nearest hit: the physics world when there is one, the CPU bounds sweep otherwise.
        std::optional<RaycastResult> raycastFirst(const Vector3& start, const Vector3& end) const;

        /// NEAREST FIRST on both paths.
        std::vector<RaycastResult> raycastAll(const Vector3& start, const Vector3& end) const;

        /// Steps by `dt` and writes transforms back; called on each fixed update with the scaled
        /// delta. To drive it from another clock, set timeScale(0) first. A no-op without a world.
        void step(float dt);

        /// Scales the fixed delta; 0 PAUSES the simulation (nothing stepped or written back) while the
        /// engine runs on. Negative is zero.
        [[nodiscard]] float timeScale() const { return _timeScale; }
        void setTimeScale(const float scale) { _timeScale = scale; }

        /// Null without a world.
        [[nodiscard]] PhysicsWorld* world() const { return _world; }

    private:
        std::optional<RaycastResult> raycastFirstCpu(const Vector3& start, const Vector3& end) const;
        std::vector<RaycastResult> raycastAllCpu(const Vector3& start, const Vector3& end) const;

        /// Resolved lazily: read at construction, before the engine stored AppOptions, it stays null.
        PhysicsWorld* resolveWorld();

        PhysicsWorld* _world = nullptr;
        float _timeScale = 1.0f;
    };
}

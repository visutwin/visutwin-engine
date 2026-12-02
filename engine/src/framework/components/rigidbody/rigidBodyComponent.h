// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "core/math/vector3.h"
#include "framework/components/component.h"

namespace visutwin::canvas
{
    class CollisionComponent;
    class PhysicsBody;
    class PhysicsWorld;

    enum class RigidBodyType
    {
        Static,
        Dynamic,
        Kinematic
    };

    /**
     * A body in the simulation supplied through `AppOptions::physicsWorld`, created lazily from
     * these settings and the sibling CollisionComponent's shape (AGENTS.md, Physics). Settings
     * update the live body; the type rebuilds it. Velocities, impulses and forces given before the
     * body exists are held and applied at creation. Only an ACTIVE body is in the world.
     */
    class RigidBodyComponent : public Component
    {
    public:
        /// Enabled before and disabled after its siblings: the body must exist before anything moves
        /// or raycasts against it.
        [[nodiscard]] int order() const override { return -1; }

        RigidBodyComponent(IComponentSystem* system, Entity* entity);
        ~RigidBodyComponent() override;

        void initializeComponentData() override {}
        void cloneFrom(const Component* source) override;
        void onDisable() override;


        RigidBodyType type() const { return _type; }
        void setType(RigidBodyType type);
        void setType(const std::string& type);

        /// Kilograms. Ignored for static and kinematic bodies.
        float mass() const { return _mass; }
        void setMass(float value);

        float friction() const { return _friction; }
        void setFriction(float value);

        /// 0 = no bounce, 1 = perfectly elastic.
        float restitution() const { return _restitution; }
        void setRestitution(float value);

        float linearDamping() const { return _linearDamping; }
        void setLinearDamping(float value);
        float angularDamping() const { return _angularDamping; }
        void setAngularDamping(float value);

        /// Before the body exists, the velocity it will be given.
        Vector3 linearVelocity() const;
        void setLinearVelocity(const Vector3& value);
        Vector3 angularVelocity() const;
        void setAngularVelocity(const Vector3& value);

        /// Newtons, over the next step only.
        void applyForce(const Vector3& force);
        /// Newton-seconds.
        void applyImpulse(const Vector3& impulse);
        void applyTorque(const Vector3& torque);
        /// Newton-metre-seconds.
        void applyTorqueImpulse(const Vector3& impulse);

        /// Moves the body outright and stops it; setting the entity's transform would be overwritten.
        void teleport(const Vector3& position);

        void activate();
        [[nodiscard]] bool isActive() const;

        CollisionComponent* collision() const;

        /// Null before the first update; a body marked for rebuilding is returned until replaced.
        [[nodiscard]] PhysicsBody* physicsBody() const { return _body; }

        /// Called by RigidBodyComponentSystem: creates the body, or removes it when not simulated(),
        /// and writes its transform to the entity.
        void syncFromSimulation(PhysicsWorld& world);

        /// This component and the sibling CollisionComponent, if any, are active.
        [[nodiscard]] bool simulated() const;

        /// Destroys the body (joints let go first); the next sync recreates it at rest.
        void removeFromSimulation();

        /// Rebuilds at the next sync keeping a dynamic body's velocities (a compound's part changed).
        void rebuildBody() { if (_body != nullptr) { markBodyStale(); } }

    private:
        // For an entity with a negative local scale or a mirrored world transform.
        void setMirroredTransform(const Vector3& position, const Quaternion& bodyRotation);

    public:
        /// Called by RigidBodyComponentSystem before the world is destroyed.
        void releaseBody(PhysicsWorld& world);

    private:
        void markBodyStale() { _bodyStale = true; }

        // Null before creation and while a rebuild is pending: calls are then held for the new body.
        [[nodiscard]] PhysicsBody* liveBody() const { return _bodyStale ? nullptr : _body; }
        void applyPendingTo(PhysicsBody& body);
        void clearPending();


        RigidBodyType _type = RigidBodyType::Static;
        float _mass = 1.0f;
        float _friction = 0.5f;
        float _restitution = 0.0f;
        float _linearDamping = 0.0f;
        float _angularDamping = 0.0f;

        // Held for a body that does not exist yet. A velocity set replaces a held impulse.
        Vector3 _pendingLinearVelocity = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 _pendingAngularVelocity = Vector3(0.0f, 0.0f, 0.0f);
        bool _hasPendingLinearVelocity = false;
        bool _hasPendingAngularVelocity = false;
        Vector3 _pendingImpulse = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 _pendingTorqueImpulse = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 _pendingForce = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 _pendingTorque = Vector3(0.0f, 0.0f, 0.0f);
        bool _hasPendingPushes = false;

        PhysicsBody* _body = nullptr;
        PhysicsWorld* _world = nullptr;
        bool _bodyStale = false;
    };
}

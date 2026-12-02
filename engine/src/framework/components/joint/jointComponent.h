// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2026
//
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "framework/destroyWatch.h"
#include "core/eventHandler.h"
#include "core/math/vector3.h"
#include "framework/components/component.h"
#include "framework/physics/physicsWorld.h"

namespace visutwin::canvas
{
    /**
     * A constraint between two rigid bodies, on its OWN entity whose world transform is the joint
     * frame, local X the primary axis (AGENTS.md, Physics). A null `entityB` pins that end to the
     * world. Built lazily and rebuilt when a setter marks it stale; only an ACTIVE joint whose ends
     * are in the world holds a constraint.
     */
    class JointComponent : public Component
    {
    public:
        JointComponent(IComponentSystem* system, Entity* entity);
        ~JointComponent() override;

        void initializeComponentData() override {}
        void cloneFrom(const Component* source) override;
        void onDisable() override;
        void resolveClonedReferences(const Component* source, const CloneNodeMap& map) override;


        PhysicsJointType type() const { return _type; }
        void setType(PhysicsJointType type);
        /// "fixed", "ball", "hinge", "slider" or "6dof".
        void setType(const std::string& type);

        Entity* entityA() const { return _entityA; }
        void setEntityA(Entity* entity);
        /// Null pins this end to the world.
        Entity* entityB() const { return _entityB; }
        void setEntityB(Entity* entity);

        /// DEGREES for a hinge, metres for a slider.
        void setLimits(float minimum, float maximum);
        void clearLimits();
        [[nodiscard]] bool hasLimits() const { return _enableLimits; }

        /// Degrees or metres per second; acts only once setMaxMotorForce is above zero.
        void setMotorSpeed(float value);
        [[nodiscard]] float motorSpeed() const { return _motorSpeed; }
        void setMaxMotorForce(float value);

        /// DEGREES.
        void setSwingLimits(float degreesY, float degreesZ);
        void setTwistLimit(float degrees);

        /// Above zero, breaks when it carries more impulse than this.
        void setBreakImpulse(float value);
        [[nodiscard]] bool isBroken() const { return _broken; }
        /// Called once, on the update the joint breaks.
        void setOnBreak(std::function<void()> callback) { _onBreak = std::move(callback); }

        /// 6dof only: free linear axes and optional springs toward `equilibrium`.
        void setLinearMotion(bool freeX, bool freeY, bool freeZ);
        void setLinearSpring(const Vector3& stiffness, const Vector3& equilibrium);

        void setJointEnabled(bool enabled);
        [[nodiscard]] bool jointEnabled() const;

        void syncToSimulation(PhysicsWorld& world);
        void releaseJoint(PhysicsWorld& world);

        /// Called by RigidBodyComponent BEFORE destroying `owner`'s body: each joint naming it
        /// releases its constraint while the pointer is good, and is rebuilt against the new body.
        static void bodyWillBeDestroyed(ComponentRegistry* registry, const Entity* owner);

    private:
        void markStale() { _stale = true; }
        void dropJoint();
        void watchEnd(Entity* entity, DestroyWatch& watch, bool isA);


        PhysicsJointType _type = PhysicsJointType::Fixed;
        Entity* _entityA = nullptr;
        Entity* _entityB = nullptr;

        bool _enableLimits = false;
        float _minLimit = 0.0f;
        float _maxLimit = 0.0f;
        float _motorSpeed = 0.0f;
        float _maxMotorForce = 0.0f;
        float _swingLimitY = 0.0f;
        float _swingLimitZ = 0.0f;
        float _twistLimit = 0.0f;
        float _breakImpulse = 0.0f;
        bool _linearFree[3] = {false, false, false};
        Vector3 _linearStiffness = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 _linearEquilibrium = Vector3(0.0f, 0.0f, 0.0f);

        PhysicsJoint* _joint = nullptr;
        PhysicsWorld* _world = nullptr;
        bool _stale = false;
        bool _wantEnabled = true;
        bool _broken = false;
        bool _warnedNoBody = false;
        // The joint stays gone until an end is set again, rather than re-pinning that end to the world.
        bool _endDestroyed = false;
        DestroyWatch _entityADestroyed;
        DestroyWatch _entityBDestroyed;
        std::function<void()> _onBreak;
    };
}

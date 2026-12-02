// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2026
//
// The physics backend seam.
//
// The engine owns no simulation. An application supplies a PhysicsWorld through
// AppOptions, exactly the way it supplies component systems, and
// RigidBodyComponentSystem drives whatever it is given. With no world supplied
// the rigid-body component keeps its previous behaviour: it holds settings and
// answers raycasts from a CPU sweep over collision bounds, and nothing moves.
//
// A Jolt-backed implementation ships in `jolt/joltPhysicsWorld.h` when the engine
// is built with VISUTWIN_PHYSICS_JOLT.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "core/math/quaternion.h"
#include "core/math/vector3.h"

namespace visutwin::canvas
{
    class Entity;

    enum class PhysicsShapeType
    {
        Box,
        Sphere,
        Capsule,
        Cylinder,
        Plane,
        Cone,        ///< radius and height, apex up +Y
        Mesh,        ///< `points` + `indices` as triangles; static or kinematic bodies only
        ConvexHull,  ///< the convex hull of `points`
        Compound     ///< the body's `children`, each at its own place in the body
    };

    enum class PhysicsMotionType
    {
        Static,     ///< never moves; cheapest, and the default
        Dynamic,    ///< moved by the simulation
        Kinematic   ///< moved by the application, pushes dynamic bodies
    };

    /// One collision shape, its fields read by `shape`. Height is the FULL height (a capsule's caps
    /// included), as CollisionComponent's.
    struct PhysicsShapeDesc
    {
        PhysicsShapeType shape = PhysicsShapeType::Box;

        Vector3 halfExtents = Vector3(0.5f, 0.5f, 0.5f);
        float radius = 0.5f;
        float height = 1.0f;

        /// Mesh and ConvexHull geometry in the shape's space, world scale applied.
        std::vector<Vector3> points;
        std::vector<uint32_t> indices;

        /// The shape's place in the body's space (the body sits at the entity); zero and identity put
        /// it at the origin.
        Vector3 offsetPosition = Vector3(0.0f, 0.0f, 0.0f);
        Quaternion offsetRotation = Quaternion();
    };

    /// A body: its shape, and for a Compound the child shapes at their offsets.
    struct PhysicsBodyDesc : PhysicsShapeDesc
    {
        PhysicsMotionType motion = PhysicsMotionType::Static;

        /// Compound only; a child may not itself be a Compound or a Mesh on a dynamic body.
        std::vector<PhysicsShapeDesc> children;

        Vector3 position = Vector3(0.0f, 0.0f, 0.0f);
        Quaternion rotation = Quaternion();

        float mass = 1.0f;
        float friction = 0.5f;
        float restitution = 0.0f;
        float linearDamping = 0.0f;
        float angularDamping = 0.0f;

        /// For raycast results; never dereferenced by the backend.
        Entity* entity = nullptr;
    };

    /// Owned by the world; valid until PhysicsWorld::destroyBody.
    class PhysicsBody
    {
    public:
        virtual ~PhysicsBody() = default;

        virtual Vector3 position() const = 0;
        virtual Quaternion rotation() const = 0;

        /// Teleports, clearing nothing: callers usually zero the velocities too.
        virtual void setTransform(const Vector3& position, const Quaternion& rotation) = 0;

        virtual Vector3 linearVelocity() const = 0;
        virtual void setLinearVelocity(const Vector3& value) = 0;
        virtual Vector3 angularVelocity() const = 0;
        virtual void setAngularVelocity(const Vector3& value) = 0;

        /// Continuous push, in newtons; applied over the next step only.
        virtual void applyForce(const Vector3& force) = 0;
        /// Instantaneous change of momentum, in newton-seconds.
        virtual void applyImpulse(const Vector3& impulse) = 0;
        virtual void applyTorque(const Vector3& torque) = 0;
        /// Instantaneous change of angular momentum, in newton-metre-seconds.
        virtual void applyTorqueImpulse(const Vector3& impulse) = 0;

        /// Take effect from the next step, keeping pose, velocities and joints; a static body ignores
        /// damping.
        virtual void setFriction(float value) = 0;
        virtual void setRestitution(float value) = 0;
        virtual void setDamping(float linear, float angular) = 0;

        /// Rescales a DYNAMIC body's mass and inertia, keeping its velocities; other motion types
        /// answer true. False when the backend cannot (mass 0, "from the shape"): rebuild the body.
        virtual bool setMass(float mass) = 0;

        /// Wakes a sleeping body. setTransform does not, so call it after a teleport.
        virtual void activate() = 0;
        [[nodiscard]] virtual bool isActive() const = 0;
    };


    enum class PhysicsJointType
    {
        Fixed,   ///< welds two bodies; no relative motion
        Ball,    ///< shared point, rotation limited by a swing/twist cone
        Hinge,   ///< one rotation axis, optionally limited and motorised
        Slider,  ///< one translation axis, optionally limited and motorised
        SixDof   ///< per-axis motion with optional springs
    };

    /// A constraint described in the JOINT FRAME: the world pose of the joint, whose local X axis
    /// is the primary axis (hinge rotation, slider travel, ball twist).
    struct PhysicsJointDesc
    {
        PhysicsJointType type = PhysicsJointType::Ball;

        PhysicsBody* bodyA = nullptr;
        /// Null anchors end B to the world.
        PhysicsBody* bodyB = nullptr;

        Vector3 framePosition = Vector3(0.0f, 0.0f, 0.0f);
        Quaternion frameRotation = Quaternion();

        /// Hinge angle in RADIANS or slider offset in metres.
        bool enableLimits = false;
        float minLimit = 0.0f;
        float maxLimit = 0.0f;

        /// Hinge (rad/s) or slider (m/s); active only when `maxMotorForce` > 0.
        float motorSpeed = 0.0f;
        float maxMotorForce = 0.0f;

        /// Ball joint swing half-angles in radians, about the two axes perpendicular to the primary.
        float swingLimitY = 0.0f;
        float swingLimitZ = 0.0f;
        float twistLimit = 0.0f;

        /// Above zero, the joint breaks (`isBroken()`) past this impulse.
        float breakImpulse = 0.0f;

        /// SixDof only: which linear axes are free, and an optional spring on each.
        bool linearFree[3] = {false, false, false};
        Vector3 linearStiffness = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 linearEquilibrium = Vector3(0.0f, 0.0f, 0.0f);
    };

    class PhysicsJoint
    {
    public:
        virtual ~PhysicsJoint() = default;

        /// A disabled joint stays allocated but stops constraining.
        virtual void setEnabled(bool enabled) = 0;
        [[nodiscard]] virtual bool enabled() const = 0;

        /// Hinge and slider only. Takes effect on the next step.
        virtual void setMotorSpeed(float speed) = 0;
        [[nodiscard]] virtual float motorSpeed() const = 0;

        /// A broken joint disables itself and stays broken.
        [[nodiscard]] virtual bool isBroken() const = 0;

    };

    struct PhysicsRaycastHit
    {
        Entity* entity = nullptr;
        Vector3 point = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 normal = Vector3(0.0f, 1.0f, 0.0f);
        float fraction = 0.0f;
    };

    class PhysicsWorld
    {
    public:
        virtual ~PhysicsWorld() = default;

        /// `dt` in seconds; a backend may substep.
        virtual void step(float dt) = 0;

        virtual void setGravity(const Vector3& gravity) = 0;
        [[nodiscard]] virtual Vector3 gravity() const = 0;

        /// Owned by the world; null when the description cannot be realised.
        virtual PhysicsBody* createBody(const PhysicsBodyDesc& desc) = 0;
        /// Also destroys every joint attached to the body.
        virtual void destroyBody(PhysicsBody* body) = 0;

        /// Owned by the world; null when neither end is a real body.
        virtual PhysicsJoint* createJoint(const PhysicsJointDesc& desc) = 0;
        virtual void destroyJoint(PhysicsJoint* joint) = 0;

        /// Nearest hit along the segment, or nothing.
        [[nodiscard]] virtual std::optional<PhysicsRaycastHit> raycastFirst(
            const Vector3& start, const Vector3& end) const = 0;
        /// Every hit along the segment, nearest first.
        [[nodiscard]] virtual std::vector<PhysicsRaycastHit> raycastAll(
            const Vector3& start, const Vector3& end) const = 0;
    };
}

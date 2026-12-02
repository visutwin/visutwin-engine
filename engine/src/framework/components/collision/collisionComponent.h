// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/math/quaternion.h"
#include "core/math/vector3.h"
#include "core/shape/boundingSphere.h"
#include "framework/components/component.h"

namespace visutwin::canvas
{
    class Mesh;
    class RenderComponent;
    class RigidBodyComponent;
    struct PhysicsShapeDesc;

    class CollisionComponent : public Component
    {
    public:
        CollisionComponent(IComponentSystem* system, Entity* entity);
        ~CollisionComponent() override;

        void initializeComponentData() override {}
        void cloneFrom(const Component* source) override;
        /// A body is simulated only while its collision component is active.
        void onDisable() override;
        /// A compound's child shape joins (or, from onDisable, leaves) its body.
        void onEnable() override;


        const std::string& type() const { return _type; }
        void setType(const std::string& type) { _type = type; }

        const Vector3& halfExtents() const { return _halfExtents; }
        void setHalfExtents(const Vector3& value) { _halfExtents = value; }

        float radius() const { return _radius; }
        void setRadius(const float value) { _radius = std::max(value, 0.001f); }

        float height() const { return _height; }
        void setHeight(const float value) { _height = std::max(value, 0.001f); }

        /// In the entity's rotated, unscaled space; the body stays at the entity. Read when the body
        /// is built.
        const Vector3& linearOffset() const { return _linearOffset; }
        void setLinearOffset(const Vector3& value) { _linearOffset = value; }
        const Quaternion& angularOffset() const { return _angularOffset; }
        void setAngularOffset(const Quaternion& value) { _angularOffset = value; }

        /// The entity's transform with the offsets applied.
        Vector3 shapePosition() const;
        Quaternion shapeRotation() const;

        /// Type 'compound': made of the descendants' shapes, stopping at a descendant with a rigid
        /// body or compound of its own (AGENTS.md, Physics).
        bool isCompound() const { return _type == "compound"; }

        /// Fills the description the world builds the body from; false when nothing is usable.
        bool describeShape(PhysicsShapeDesc& out, std::vector<PhysicsShapeDesc>* children, bool dynamic) const;

        /// The nearest ancestor compound with a rigid body; null when none, or this entity has its own.
        RigidBodyComponent* compoundBody() const;

        BoundingSphere worldBounds() const;

        /// 'mesh': in the entity's space; empty takes the entity's RenderComponent meshes.
        const std::vector<std::shared_ptr<Mesh>>& render() const { return _render; }
        void setRender(const std::vector<std::shared_ptr<Mesh>>& meshes) { _render = meshes; }

        /// 'mesh': collide with the convex hull.
        /// DEVIATION: a DYNAMIC body always takes the hull (Jolt simulates triangle meshes only on
        /// static and kinematic bodies); upstream's Ammo gives it the triangle mesh.
        bool convexHull() const { return _convexHull; }
        void setConvexHull(const bool value) { _convexHull = value; }

        /// In the entity's space, scaled by its world scale, from the meshes' CPU copies.
        void collectMeshGeometry(std::vector<Vector3>& points, std::vector<uint32_t>& indices) const;

    private:

        std::string _type = "box";
        Vector3 _halfExtents = Vector3(0.5f, 0.5f, 0.5f);
        float _radius = 0.5f;
        float _height = 2.0f;
        std::vector<std::shared_ptr<Mesh>> _render;
        bool _convexHull = false;
        Vector3 _linearOffset = Vector3(0.0f, 0.0f, 0.0f);
        Quaternion _angularOffset = Quaternion();
    };
}

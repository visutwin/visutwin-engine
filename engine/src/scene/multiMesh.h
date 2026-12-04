// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// Several meshes of one vertex format drawn by ONE mesh instance as one multi-draw: their
// vertices and indices copied into one pool, their instances into one buffer grouped by mesh, a
// sub-draw per mesh. Given to MeshInstance::setMultiMesh; with GPU culling each mesh's visible
// instances are compacted into its own range and the meshes drawn by one indirect multi-draw.
//
#pragma once

#include <memory>
#include <vector>

#include "core/math/color.h"
#include "core/math/matrix4.h"
#include "core/shape/boundingBox.h"
#include "scene/drawCommands.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class IndexBuffer;
    class Mesh;
    class VertexBuffer;
    class VertexFormat;

    class MultiMesh
    {
    public:
        explicit MultiMesh(GraphicsDevice* device);

        /// Adds a mesh (its first primitive, triangles) and returns its member index, or -1 when it
        /// has no CPU copy of its geometry or another vertex format than the first mesh's.
        int addMesh(const std::shared_ptr<Mesh>& mesh);

        /// Adds an instance of member `member`, its matrix in the drawing node's space.
        void addInstance(int member, const Matrix4& transform, const Color& color = Color(1.0f, 1.0f, 1.0f, 1.0f));

        /// Builds the pooled geometry, the instance buffers and the sub-draws; call after the last
        /// addMesh / addInstance, and again after more. False when there is nothing to draw.
        bool build();

        /// The pooled geometry, its primitive spanning every member.
        const std::shared_ptr<Mesh>& mesh() const { return _mesh; }
        /// The instances in the 80-byte coloured format, grouped by member.
        const std::shared_ptr<VertexBuffer>& instanceBuffer() const { return _instanceBuffer; }
        /// One uint per instance: its member.
        const std::shared_ptr<VertexBuffer>& drawIdBuffer() const { return _drawIdBuffer; }
        /// One InstanceCullMember per member.
        const std::shared_ptr<VertexBuffer>& memberBuffer() const { return _memberBuffer; }
        /// One sub-draw per member, every instance of it.
        const DrawCommands& commands() const { return _commands; }

        int memberCount() const { return static_cast<int>(_members.size()); }
        int instanceCount() const { return _instanceCount; }
        /// Every instance's bounds, in the drawing node's space.
        const BoundingBox& localAabb() const { return _localAabb; }
        /// A member's bounding radius about each instance's origin (instance scale included).
        float memberRadius(int member) const;

    private:
        struct Instance
        {
            Matrix4 transform;
            Color color;
        };
        struct Member
        {
            std::shared_ptr<Mesh> mesh;
            std::vector<Instance> instances;
        };

        GraphicsDevice* _device;
        std::shared_ptr<VertexFormat> _format;
        std::vector<Member> _members;
        std::vector<float> _radii;

        std::shared_ptr<Mesh> _mesh;
        std::shared_ptr<VertexBuffer> _instanceBuffer;
        std::shared_ptr<VertexBuffer> _drawIdBuffer;
        std::shared_ptr<VertexBuffer> _memberBuffer;
        DrawCommands _commands{0};
        int _instanceCount = 0;
        BoundingBox _localAabb;
    };
}

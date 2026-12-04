// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
#include "multiMesh.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <spdlog/spdlog.h>

#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/instanceCuller.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/mesh.h"

namespace visutwin::canvas
{
    namespace
    {
        constexpr size_t kInstanceBytes = VertexFormat::INSTANCING_MATRIX_COLOR_SIZE;

        /// The indices of `primitive` as uint32, or 0..count-1 for an unindexed one.
        bool readIndices(const Mesh& mesh, const Primitive& primitive, std::vector<uint32_t>& out)
        {
            const auto ib = mesh.getIndexBuffer();
            if (!primitive.indexed || !ib) {
                for (int i = 0; i < primitive.count; ++i) {
                    out.push_back(static_cast<uint32_t>(primitive.base + i));
                }
                return true;
            }
            const auto& storage = ib->storage();
            const size_t size = ib->format() == INDEXFORMAT_UINT32 ? 4 : ib->format() == INDEXFORMAT_UINT16 ? 2 : 1;
            if (storage.size() < (static_cast<size_t>(primitive.base) + static_cast<size_t>(primitive.count)) * size) {
                return false;
            }
            for (int i = 0; i < primitive.count; ++i) {
                const uint8_t* p = storage.data() + (static_cast<size_t>(primitive.base) + static_cast<size_t>(i)) * size;
                uint32_t value = 0;
                if (size == 4) {
                    std::memcpy(&value, p, 4);
                } else if (size == 2) {
                    uint16_t v16 = 0;
                    std::memcpy(&v16, p, 2);
                    value = v16;
                } else {
                    value = *p;
                }
                out.push_back(value + static_cast<uint32_t>(primitive.baseVertex));
            }
            return true;
        }

        /// The farthest vertex from the mesh's origin, or the corner of its bounds where the
        /// positions are not float3.
        float meshRadius(const Mesh& mesh, const VertexFormat& format, const std::vector<uint8_t>& vertices,
            const size_t vertexCount)
        {
            for (const VertexElement& element : format.elements()) {
                if (element.semantic != VertexSemantic::SEMANTIC_POSITION) {
                    continue;
                }
                if (element.dataType != VertexDataType::TYPE_FLOAT32 || element.componentCount < 3) {
                    break;
                }
                const size_t stride = static_cast<size_t>(format.size());
                float largest = 0.0f;
                for (size_t v = 0; v < vertexCount; ++v) {
                    float p[3];
                    std::memcpy(p, vertices.data() + v * stride + element.offset, sizeof(p));
                    largest = std::max(largest, p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
                }
                return std::sqrt(largest);
            }
            const Vector3 c = mesh.aabb().center();
            const Vector3 h = mesh.aabb().halfExtents();
            return Vector3(std::abs(c.getX()) + h.getX(), std::abs(c.getY()) + h.getY(),
                std::abs(c.getZ()) + h.getZ()).length();
        }

        float largestAxisScale(const Matrix4& m)
        {
            float largest = 0.0f;
            for (int c = 0; c < 3; ++c) {
                const Vector4 column = m.getColumn(c);
                largest = std::max(largest, Vector3(column.getX(), column.getY(), column.getZ()).length());
            }
            return largest;
        }
    }

    MultiMesh::MultiMesh(GraphicsDevice* device) : _device(device) {}

    int MultiMesh::addMesh(const std::shared_ptr<Mesh>& mesh)
    {
        const auto vb = mesh ? mesh->getVertexBuffer() : nullptr;
        if (!vb || !vb->format() || vb->storage().empty()) {
            spdlog::warn("MultiMesh: a mesh without a CPU copy of its vertices is not added");
            return -1;
        }
        if (mesh->getPrimitive().type != PrimitiveType::PRIMITIVE_TRIANGLES) {
            spdlog::warn("MultiMesh: only triangle meshes are added");
            return -1;
        }
        if (!_format) {
            _format = vb->format();
        } else if (vb->format()->renderingHash() != _format->renderingHash()) {
            spdlog::warn("MultiMesh: a mesh of another vertex format than the first is not added");
            return -1;
        }
        _members.push_back(Member{mesh, {}});
        return static_cast<int>(_members.size()) - 1;
    }

    void MultiMesh::addInstance(const int member, const Matrix4& transform, const Color& color)
    {
        if (member < 0 || member >= memberCount()) {
            return;
        }
        _members[static_cast<size_t>(member)].instances.push_back(Instance{transform, color});
    }

    float MultiMesh::memberRadius(const int member) const
    {
        return member >= 0 && member < static_cast<int>(_radii.size()) ? _radii[static_cast<size_t>(member)] : 0.0f;
    }

    bool MultiMesh::build()
    {
        if (!_device || _members.empty() || !_format) {
            return false;
        }
        const size_t stride = static_cast<size_t>(_format->size());
        std::vector<uint8_t> vertices;
        std::vector<uint32_t> indices;
        std::vector<uint8_t> instances;
        std::vector<uint32_t> drawIds;
        std::vector<InstanceCullMember> table;
        _radii.assign(_members.size(), 0.0f);
        _commands = DrawCommands(static_cast<int>(_members.size()));
        _instanceCount = 0;
        bool haveBounds = false;

        for (size_t m = 0; m < _members.size(); ++m) {
            const Member& member = _members[m];
            const auto vb = member.mesh->getVertexBuffer();
            const auto& source = vb->storage();
            const size_t vertexCount = std::min(source.size() / stride, static_cast<size_t>(vb->numVertices()));
            const size_t firstVertex = vertices.size() / stride;
            const size_t firstIndex = indices.size();
            vertices.insert(vertices.end(), source.begin(), source.begin() + static_cast<std::ptrdiff_t>(vertexCount * stride));
            if (!readIndices(*member.mesh, member.mesh->getPrimitive(), indices)) {
                spdlog::warn("MultiMesh: mesh {} has no CPU copy of its indices", m);
                indices.resize(firstIndex);
            }
            const int indexCount = static_cast<int>(indices.size() - firstIndex);

            const BoundingBox& aabb = member.mesh->aabb();
            const float radius = meshRadius(*member.mesh, *_format, source, vertexCount);

            const int firstInstance = _instanceCount;
            float largestScale = 0.0f;
            for (const Instance& instance : member.instances) {
                const size_t at = instances.size();
                instances.resize(at + kInstanceBytes);
                std::memcpy(instances.data() + at, &instance.transform, sizeof(Matrix4));
                const float color[4] = {instance.color.r, instance.color.g, instance.color.b, instance.color.a};
                std::memcpy(instances.data() + at + sizeof(Matrix4), color, sizeof(color));
                drawIds.push_back(static_cast<uint32_t>(m));
                largestScale = std::max(largestScale, largestAxisScale(instance.transform));

                BoundingBox bounds;
                bounds.setFromTransformedAabb(aabb, instance.transform);
                if (haveBounds) {
                    _localAabb.add(bounds);
                } else {
                    _localAabb = bounds;
                    haveBounds = true;
                }
            }
            const int count = static_cast<int>(member.instances.size());
            _instanceCount += count;
            _radii[m] = radius * largestScale;

            _commands.add(static_cast<int>(m), indexCount, count, static_cast<int>(firstIndex),
                static_cast<int>(firstVertex), firstInstance);
            InstanceCullMember row;
            row.indexCount = static_cast<uint32_t>(indexCount);
            row.firstIndex = static_cast<uint32_t>(firstIndex);
            row.baseVertex = static_cast<int32_t>(firstVertex);
            row.firstInstance = static_cast<uint32_t>(firstInstance);
            row.radius = _radii[m];
            table.push_back(row);
        }
        _commands.update(static_cast<int>(_members.size()));
        if (vertices.empty() || indices.empty() || _instanceCount == 0) {
            return false;
        }

        const int vertexCount = static_cast<int>(vertices.size() / stride);
        VertexBufferOptions vertexOptions;
        vertexOptions.data = std::move(vertices);
        auto vertexBuffer = _device->createVertexBuffer(_format, vertexCount, vertexOptions);
        std::vector<uint8_t> indexBytes(indices.size() * sizeof(uint32_t));
        std::memcpy(indexBytes.data(), indices.data(), indexBytes.size());
        auto indexBuffer = _device->createIndexBuffer(INDEXFORMAT_UINT32, static_cast<int>(indices.size()), indexBytes);

        VertexBufferOptions instanceOptions;
        instanceOptions.data = std::move(instances);
        _instanceBuffer = _device->createVertexBuffer(VertexFormat::colorInstancingFormat(), _instanceCount,
            instanceOptions);

        VertexBufferOptions idOptions;
        idOptions.data.resize(drawIds.size() * sizeof(uint32_t));
        std::memcpy(idOptions.data.data(), drawIds.data(), idOptions.data.size());
        _drawIdBuffer = _device->createVertexBuffer(std::make_shared<VertexFormat>(4, true, false),
            static_cast<int>(drawIds.size()), idOptions);

        VertexBufferOptions memberOptions;
        memberOptions.data.resize(table.size() * sizeof(InstanceCullMember));
        std::memcpy(memberOptions.data.data(), table.data(), memberOptions.data.size());
        _memberBuffer = _device->createVertexBuffer(
            std::make_shared<VertexFormat>(static_cast<int>(sizeof(InstanceCullMember)), true, false),
            static_cast<int>(table.size()), memberOptions);

        if (!vertexBuffer || !indexBuffer || !_instanceBuffer || !_drawIdBuffer || !_memberBuffer) {
            return false;
        }
        if (!_mesh) {
            _mesh = std::make_shared<Mesh>();
        }
        _mesh->setVertexBuffer(vertexBuffer);
        _mesh->setIndexBuffer(indexBuffer);
        Primitive primitive;
        primitive.type = PrimitiveType::PRIMITIVE_TRIANGLES;
        primitive.base = 0;
        primitive.count = static_cast<int>(indices.size());
        primitive.indexed = true;
        _mesh->setPrimitive(primitive);
        // The pool's own bounds: every member at its origin.
        BoundingBox meshBounds = _members.front().mesh->aabb();
        for (const Member& member : _members) {
            meshBounds.add(member.mesh->aabb());
        }
        _mesh->setAabb(meshBounds);
        return true;
    }
}

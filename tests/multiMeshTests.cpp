// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// MultiMesh on a CPU-buffer stub device: the pooled vertices and indices, the instances grouped by
// mesh with their member ids, the per-member cull table and sub-draws, the bounds, and what
// MeshInstance::setMultiMesh takes from it.

#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "framework/components/render/primitiveGeometry.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/instanceCuller.h"
#include "platform/graphics/vertexBuffer.h"
#include "scene/graphNode.h"
#include "scene/materials/standardMaterial.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/multiMesh.h"
#include "support/check.h"
#include "support/stubDevice.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    std::vector<uint32_t> indicesOf(const Mesh& mesh)
    {
        std::vector<uint32_t> out;
        const auto ib = mesh.getIndexBuffer();
        const auto& bytes = ib->storage();
        const Primitive primitive = mesh.getPrimitive();
        for (int i = 0; i < primitive.count; ++i) {
            uint32_t value = 0;
            if (ib->format() == INDEXFORMAT_UINT32) {
                std::memcpy(&value, bytes.data() + (primitive.base + i) * 4, 4);
            } else {
                uint16_t v16 = 0;
                std::memcpy(&v16, bytes.data() + (primitive.base + i) * 2, 2);
                value = v16;
            }
            out.push_back(value);
        }
        return out;
    }

    float lo(const BoundingBox& b, const int axis) { return b.center()[axis] - b.halfExtents()[axis]; }
    float hi(const BoundingBox& b, const int axis) { return b.center()[axis] + b.halfExtents()[axis]; }

    template <typename T>
    std::vector<T> elementsOf(const VertexBuffer& buffer)
    {
        std::vector<T> out(buffer.storage().size() / sizeof(T));
        std::memcpy(out.data(), buffer.storage().data(), out.size() * sizeof(T));
        return out;
    }
}

int main()
{
    std::cout << std::unitbuf;
    auto device = std::make_shared<StubGraphicsDevice>(StubGraphicsDevice::Options{.cpuBuffers = true,
        .keepIndexData = true});
    const auto box = createMeshFromGeometry(device, createBoxGeometry());
    const auto sphere = createMeshFromGeometry(device, createSphereGeometry(1.0f, 8, 8));
    if (!box || !sphere) {
        check(false, "the box and sphere meshes are created");
        return finish("multi-mesh");
    }
    const int boxVertices = box->getVertexBuffer()->numVertices();
    const int boxIndices = box->getPrimitive().count;
    const int sphereIndices = sphere->getPrimitive().count;

    MultiMesh multi(device.get());
    check(!multi.build(), "an empty MultiMesh builds nothing");
    check(multi.addMesh(nullptr) == -1, "a null mesh is refused");
    check(multi.addMesh(box) == 0 && multi.addMesh(sphere) == 1, "the meshes are members 0 and 1");

    const Matrix4 scaled = Matrix4::trs(Vector3(5.0f, 0.0f, 0.0f), Quaternion(), Vector3(2.0f, 2.0f, 2.0f));
    // Added out of member order: the buffer groups them by member.
    multi.addInstance(1, Matrix4::translation(Vector3(0.0f, 3.0f, 0.0f)), Color(1.0f, 0.0f, 0.0f, 1.0f));
    multi.addInstance(0, Matrix4::identity());
    multi.addInstance(0, scaled);
    multi.addInstance(1, Matrix4::translation(Vector3(0.0f, -3.0f, 0.0f)));
    multi.addInstance(0, Matrix4::translation(Vector3(-10.0f, 0.0f, 0.0f)));
    multi.addInstance(7, Matrix4::identity());
    check(multi.build(), "it builds");
    check(multi.memberCount() == 2 && multi.instanceCount() == 5,
        "two members and five instances (one for a member that does not exist is ignored)");

    const DrawCommands& commands = multi.commands();
    const auto& c0 = commands.command(0);
    const auto& c1 = commands.command(1);
    check(commands.count() == 2, "a sub-draw per member");
    check(c0.count == boxIndices && c0.instanceCount == 3 && c0.first == 0 && c0.baseVertex == 0 &&
            c0.firstInstance == 0, "the box: its indices from 0, its three instances from 0");
    check(c1.count == sphereIndices && c1.instanceCount == 2 && c1.first == boxIndices &&
            c1.baseVertex == boxVertices && c1.firstInstance == 3,
        "the sphere: its indices after the box's, its vertices after the box's, its instances from 3");

    const auto& pool = multi.mesh();
    check(pool && pool->getIndexBuffer() && pool->getIndexBuffer()->format() == INDEXFORMAT_UINT32,
        "the pool's indices are 32-bit");
    const auto pooled = indicesOf(*pool);
    const auto boxOwn = indicesOf(*box);
    const auto sphereOwn = indicesOf(*sphere);
    check(pooled.size() == boxOwn.size() + sphereOwn.size() &&
            std::equal(boxOwn.begin(), boxOwn.end(), pooled.begin()) &&
            std::equal(sphereOwn.begin(), sphereOwn.end(), pooled.begin() + static_cast<long>(boxOwn.size())),
        "each mesh's indices are copied as they are, the base vertex placing them");
    const auto& poolVertices = pool->getVertexBuffer()->storage();
    const auto& sphereVertices = sphere->getVertexBuffer()->storage();
    check(poolVertices.size() == box->getVertexBuffer()->storage().size() + sphereVertices.size() &&
            std::memcmp(poolVertices.data() + box->getVertexBuffer()->storage().size(), sphereVertices.data(),
                sphereVertices.size()) == 0,
        "the vertices follow one another");
    check(pool->getPrimitive().count == boxIndices + sphereIndices && pool->getPrimitive().indexed,
        "the pool's primitive spans every member");

    check(elementsOf<uint32_t>(*multi.drawIdBuffer()) == std::vector<uint32_t>{0, 0, 0, 1, 1},
        "each instance's member, grouped");
    const auto records = elementsOf<float>(*multi.instanceBuffer());
    check(records.size() == 5 * 20 && records[3 * 20 + 13] == 3.0f && records[3 * 20 + 16] == 1.0f &&
            records[3 * 20 + 17] == 0.0f && records[1 * 20 + 12] == 5.0f,
        "the records are the matrix then the colour, in member order");

    const auto table = elementsOf<InstanceCullMember>(*multi.memberBuffer());
    const float boxRadius = std::sqrt(0.75f) * 2.0f;
    check(table.size() == 2 && table[1].indexCount == static_cast<uint32_t>(sphereIndices) &&
            table[1].firstIndex == static_cast<uint32_t>(boxIndices) &&
            table[1].baseVertex == boxVertices && table[1].firstInstance == 3,
        "the cull table carries each member's command");
    check(std::abs(table[0].radius - boxRadius) < 1e-4f && std::abs(multi.memberRadius(0) - boxRadius) < 1e-4f,
        "the box's radius is its corner distance times its largest instance scale: " +
            std::to_string(table[0].radius));
    check(std::abs(table[1].radius - 1.0f) < 1e-3f, "the sphere's radius is 1: " + std::to_string(table[1].radius));

    const BoundingBox& bounds = multi.localAabb();
    check(std::abs(lo(bounds, 0) + 10.5f) < 1e-4f && std::abs(hi(bounds, 0) - 6.0f) < 1e-4f &&
            std::abs(hi(bounds, 1) - 4.0f) < 1e-3f && std::abs(lo(bounds, 1) + 4.0f) < 1e-3f,
        "the bounds hold every instance");

    std::cout << "a mesh instance\n";
    auto material = std::make_shared<StandardMaterial>();
    GraphNode node;
    MeshInstance instance(multi.mesh(), material, &node);
    auto shared = std::shared_ptr<MultiMesh>(&multi, [](MultiMesh*) {});
    instance.setMultiMesh(shared);
    check(instance.multiMesh() == shared && instance.instancingCount() == 5,
        "it draws the MultiMesh's instances");
    const DrawCommands* drawn = instance.drawCommandsFor(nullptr);
    check(drawn && drawn->count() == 2 && drawn->command(1).firstInstance == 3,
        "as the MultiMesh's sub-draws, for every camera");
    const BoundingBox world = instance.aabb();
    check(std::abs(lo(world, 0) + 10.5f) < 1e-4f, "bounded by the MultiMesh's bounds");

    MeshInstance other(box, material, &node);
    other.setMultiMesh(shared);
    check(!other.multiMesh(), "an instance drawing another mesh is refused");

    instance.setMultiMesh(nullptr);
    check(!instance.multiMesh() && !instance.drawCommandsFor(nullptr) && instance.instancingCount() == 0,
        "null drops the sub-draws and the instances");

    return finish("multi-mesh");
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// Generated levels of detail (scene/geometry/meshLod.h, framework/components/render/renderLods.h):
//   - the chain of a dense sphere: fewer triangles at every level, each removing at least what
//     minReduction asks, errors that never shrink and stay under the bound, indices that stay
//     in the source's vertices, and no level surface farther from the sphere than its error;
//   - a cube, which has nothing to remove, keeps its one level;
//   - the switch distances, against the closed form, with each band clear of the next and two
//     neighbouring levels covering every distance exactly once;
//   - the meshes: each level shares the source's vertex buffer and bounds, in 16-bit indices;
//   - positions and normals at different strides, and the option clamps;
//   - degenerate distance inputs (zero errors, radius or scale; a field of view of 180+);
//   - the cache: one chain per mesh and options, the source never kept, erase;
//   - vertex layouts the simplifier cannot read in place (unaligned, over 256 bytes), repacked;
//   - a primitive with a base past 0, a negative base, a partial triangle, 32-bit indices;
//   - a render component: one instance per level on the entity's node with complementary
//     ranges, the distances worked out again for a new scale or pixel error, a second call
//     adding nothing, the undo, levels sharing the source's skin and
//     keeping its clipping and render style, and an entity clone sharing one skin of its own;
//   - batching: an entity with levels is left out of its batch group whole.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "framework/batching/batch.h"
#include "framework/batching/batchGroup.h"
#include "framework/batching/batchManager.h"
#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/components/render/renderLods.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/geometry/meshLod.h"
#include "scene/materials/standardMaterial.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/skin.h"
#include "scene/skinInstance.h"
#include "support/check.h"
#include "support/stubDevice.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    // Positions and normals interleaved, as a mesh's vertex buffer holds them.
    std::vector<float> interleave(const PrimitiveGeometry& geometry)
    {
        const size_t count = geometry.positions.size() / 3;
        std::vector<float> vertices(count * 6);
        for (size_t i = 0; i < count; ++i) {
            std::copy_n(&geometry.positions[i * 3], 3, &vertices[i * 6]);
            std::copy_n(&geometry.normals[i * 3], 3, &vertices[i * 6 + 3]);
        }
        return vertices;
    }

    // A sphere's positions and normals at `stride` bytes per vertex, the position at
    // `positionOffset` and the normal at `normalOffset` (bytes; any alignment), with 32-bit
    // indices and the bounds of `reference`.
    std::shared_ptr<Mesh> sphereWithLayout(const std::shared_ptr<GraphicsDevice>& device,
        const PrimitiveGeometry& sphere, const Mesh& reference, const uint32_t stride, const uint32_t positionOffset,
        const uint32_t normalOffset)
    {
        const size_t count = sphere.positions.size() / 3;
        auto format = std::make_shared<VertexFormat>(static_cast<int>(stride), std::vector<VertexElement>{
            {VertexSemantic::SEMANTIC_POSITION, VertexDataType::TYPE_FLOAT32, 3, positionOffset},
            {VertexSemantic::SEMANTIC_NORMAL, VertexDataType::TYPE_FLOAT32, 3, normalOffset}});
        VertexBufferOptions vertexOptions;
        vertexOptions.data.assign(count * stride, 0);
        for (size_t i = 0; i < count; ++i) {
            std::memcpy(vertexOptions.data.data() + i * stride + positionOffset, &sphere.positions[i * 3],
                sizeof(float) * 3);
            std::memcpy(vertexOptions.data.data() + i * stride + normalOffset, &sphere.normals[i * 3],
                sizeof(float) * 3);
        }
        std::vector<uint8_t> indexBytes(sphere.indices.size() * 4);
        for (size_t i = 0; i < sphere.indices.size(); ++i) {
            const auto index = static_cast<uint32_t>(sphere.indices[i]);
            std::memcpy(indexBytes.data() + i * 4, &index, 4);
        }
        auto mesh = std::make_shared<Mesh>();
        mesh->setVertexBuffer(device->createVertexBuffer(format, static_cast<int>(count), vertexOptions));
        mesh->setIndexBuffer(device->createIndexBuffer(INDEXFORMAT_UINT32, static_cast<int>(sphere.indices.size()),
            indexBytes), 0);
        Primitive primitive;
        primitive.type = PRIMITIVE_TRIANGLES;
        primitive.count = static_cast<int>(sphere.indices.size());
        primitive.indexed = true;
        mesh->setPrimitive(primitive, 0);
        mesh->setAabb(reference.aabb());
        return mesh;
    }

    // A level mesh's 16-bit indices.
    std::vector<uint32_t> levelIndices(const Mesh& level)
    {
        const auto& storage = level.getIndexBuffer(0)->storage();
        std::vector<uint32_t> indices(storage.size() / 2);
        for (size_t i = 0; i < indices.size(); ++i) {
            uint16_t value;
            std::memcpy(&value, storage.data() + i * 2, 2);
            indices[i] = value;
        }
        return indices;
    }

    void checkChain()
    {
        std::cout << "the chain of a dense sphere\n";
        const PrimitiveGeometry sphere = createSphereGeometry(1.0f, 64, 64);
        const std::vector<float> vertices = interleave(sphere);
        const size_t vertexCount = sphere.positions.size() / 3;
        const std::vector<uint32_t> indices(sphere.indices.begin(), sphere.indices.end());
        MeshLodOptions options;
        options.maxLevels = 5;
        const auto chain = simplifyLodChain(vertices.data(), sizeof(float) * 6, vertices.data() + 3,
            sizeof(float) * 6, vertexCount, indices, options);

        check(chain.size() >= 4, "a dense sphere yields several levels: " + std::to_string(chain.size()));
        check(chain[0].indices == indices && chain[0].error == 0.0f, "level 0 is the source, with no error");
        bool fewer = true;
        bool growing = true;
        bool bounded = true;
        bool valid = true;
        bool within = true;
        for (size_t level = 1; level < chain.size(); ++level) {
            const auto& current = chain[level].indices;
            const auto& previous = chain[level - 1].indices;
            fewer = fewer && current.size() % 3 == 0 &&
                static_cast<double>(current.size()) <= options.minReduction * static_cast<double>(previous.size());
            growing = growing && chain[level].error >= chain[level - 1].error;
            // The sphere's size is its diameter; the error is in its units.
            bounded = bounded && chain[level].error <= options.maxError * 2.0f + 1e-5f;
            for (const uint32_t index : current) {
                valid = valid && index < vertexCount;
            }
            // Every triangle of the level is a chord of the sphere, sunk below it by at most the
            // error the simplifier reported: its centroid is the deepest point of a small one.
            float deepest = 0.0f;
            for (size_t t = 0; t + 2 < current.size(); t += 3) {
                float centroid[3] = {0.0f, 0.0f, 0.0f};
                for (int corner = 0; corner < 3; ++corner) {
                    for (int axis = 0; axis < 3; ++axis) {
                        centroid[axis] += sphere.positions[current[t + corner] * 3 + axis] / 3.0f;
                    }
                }
                const float radius = std::sqrt(centroid[0] * centroid[0] + centroid[1] * centroid[1] +
                    centroid[2] * centroid[2]);
                deepest = std::max(deepest, 1.0f - radius);
            }
            // The distances take the error twice (LodDistanceOptions::errorScale), and must.
            const float scaled = chain[level].error * LodDistanceOptions{}.errorScale;
            within = within && deepest <= scaled + 1e-4f;
            if (deepest > scaled + 1e-4f) {
                std::cout << "  level " << level << ": deepest centroid " << deepest << ", error "
                          << chain[level].error << "\n";
            }
        }
        check(fewer, "every level keeps at most minReduction of the triangles before it");
        check(growing, "the errors never shrink");
        check(bounded, "no error passes maxError of the mesh's size");
        check(valid, "every index stays in the source's vertices");
        check(within, "no level's surface sinks farther from the sphere than errorScale times its error");

        // The same attributes in streams of their own, the positions as float4 (stride 16) and
        // the normals as float3 (stride 12): the simplifier reads each at its own stride, so the
        // chain is the interleaved one's.
        std::vector<float> positions4(vertexCount * 4, 1.0f);
        std::vector<float> normals3(vertexCount * 3);
        for (size_t i = 0; i < vertexCount; ++i) {
            std::copy_n(&vertices[i * 6], 3, &positions4[i * 4]);
            std::copy_n(&vertices[i * 6 + 3], 3, &normals3[i * 3]);
        }
        const auto planar = simplifyLodChain(positions4.data(), sizeof(float) * 4, normals3.data(), sizeof(float) * 3,
            vertexCount, indices, options);
        bool samePlanar = planar.size() == chain.size();
        for (size_t level = 0; samePlanar && level < chain.size(); ++level) {
            samePlanar = planar[level].indices == chain[level].indices &&
                near(planar[level].error, chain[level].error, 1e-6f);
        }
        check(samePlanar, "positions and normals at different strides simplify as interleaved ones");
        const auto positionsOnly = simplifyLodChain(vertices.data(), sizeof(float) * 6, nullptr, 0, vertexCount,
            indices, options);
        check(positionsOnly.size() > 1 && positionsOnly[1].indices != chain[1].indices,
            "the normals weigh in: without them the first level differs");

        MeshLodOptions noRemoval = options;
        noRemoval.minReduction = 1.5f;
        noRemoval.maxError = -1.0f;
        const auto clamped = simplifyLodChain(vertices.data(), sizeof(float) * 6, vertices.data() + 3,
            sizeof(float) * 6, vertexCount, indices, noRemoval);
        bool removes = true;
        for (size_t level = 1; level < clamped.size(); ++level) {
            removes = removes && clamped[level].indices.size() < clamped[level - 1].indices.size();
        }
        check(removes, "a minReduction of 1 or more is clamped: every level still removes triangles");

        options.maxLevels = 0;
        check(simplifyLodChain(vertices.data(), sizeof(float) * 6, vertices.data() + 3, sizeof(float) * 6,
                  vertexCount, indices, options).size() == 1, "maxLevels 0 makes the source alone");

        std::cout << "a cube\n";
        const PrimitiveGeometry box = createBoxGeometry();
        const std::vector<float> boxVertices = interleave(box);
        const std::vector<uint32_t> boxIndices(box.indices.begin(), box.indices.end());
        const auto boxChain = simplifyLodChain(boxVertices.data(), sizeof(float) * 6, boxVertices.data() + 3,
            sizeof(float) * 6, box.positions.size() / 3, boxIndices, MeshLodOptions{});
        check(boxChain.size() == 1, "a cube has nothing to remove and keeps its one level");
    }

    void checkDistances()
    {
        std::cout << "switch distances\n";
        // A 90-degree field of view over 2 pixels: a focal length of 1, so with an error scale
        // of 1 a level is drawn from error x scale / pixel error + radius.
        LodDistanceOptions options;
        options.verticalFovDegrees = 90.0f;
        options.viewportHeight = 2.0f;
        options.pixelError = 0.5f;
        options.band = 0.25f;
        options.errorScale = 1.0f;
        const std::vector<float> errors = {0.0f, 1.0f, 3.0f};
        const auto ranges = lodVisibilityRanges(errors, 2.0f, 1.5f, options);
        check(ranges.size() == 3, "one range per level");
        // Switches: 1 x 2 / 0.5 + 3 = 7, then 3 x 2 / 0.5 + 3 = 15.
        check(near(ranges[0].fadeInEnd, 0.0f, 1e-6f) && near(ranges[0].fadeOutStart, 7.0f, 1e-5f) &&
                  near(ranges[0].fadeOutEnd, 8.75f, 1e-5f),
            "level 0 from 0, fading out over [7, 8.75]");
        check(near(ranges[1].fadeInStart, 7.0f, 1e-5f) && near(ranges[1].fadeInEnd, 8.75f, 1e-5f) &&
                  near(ranges[1].fadeOutStart, 15.0f, 1e-5f) && near(ranges[1].fadeOutEnd, 18.75f, 1e-5f),
            "level 1 fading in where 0 fades out, out over [15, 18.75]");
        check(near(ranges[2].fadeInStart, 15.0f, 1e-5f) && std::isinf(ranges[2].fadeOutStart),
            "the last level drawn to infinity");
        bool once = true;
        for (float d = 0.0f; d < 25.0f; d += 0.01f) {
            float covered = 0.0f;
            for (const auto& range : ranges) {
                const float fade = range.fadeAt(d);
                covered += fade < 0.0f ? -fade : fade;
            }
            once = once && near(covered, 1.0f, 1e-4f);
        }
        check(once, "at every distance the levels' shares add to one");

        const auto pushed = lodVisibilityRanges({0.0f, 1.0f, 1.1f}, 2.0f, 1.5f, options);
        check(pushed[2].fadeInStart >= pushed[1].fadeInEnd - 1e-5f,
            "a switch inside the band before it is pushed out of the band");
        options.band = 0.0f;
        const auto hard = lodVisibilityRanges({0.0f, 1.0f, 1.0f}, 1.0f, 0.0f, options);
        check(hard[1].fadeOutStart > hard[1].fadeInStart, "with no band, equal errors still give each level a range");

        // Degenerate inputs: errors and a radius of 0 (a flat mesh whose levels move nothing),
        // a scale of 0, a field of view of 180 degrees or more.
        options.band = 0.15f;
        const auto zero = lodVisibilityRanges({0.0f, 0.0f, 0.0f}, 1.0f, 0.0f, options);
        const auto scaledAway = lodVisibilityRanges({0.0f, 1.0f, 2.0f}, 0.0f, 1.0f, options);
        bool allLimit = true;
        for (const auto* set : {&zero, &scaledAway}) {
            for (const auto& range : *set) {
                allLimit = allLimit && range.limits();
            }
        }
        check(allLimit, "zero errors, radius or scale still give every level a range that limits (no re-simplify)");
        check(zero[0].fadeOutStart > 0.0f && zero[1].fadeInStart > 0.0f && zero[2].fadeInStart > 0.0f,
            "with zero errors every switch is above 0");
        options.verticalFovDegrees = 200.0f;
        const auto wide = lodVisibilityRanges({0.0f, 1.0f, 2.0f}, 1.0f, 1.0f, options);
        check(std::isfinite(wide[1].fadeInStart) && wide[1].fadeInStart > 0.0f &&
                  wide[2].fadeInStart > wide[1].fadeInStart,
            "a field of view of 180 degrees or more is clamped: finite, positive, increasing switches");
    }

    void checkMeshes()
    {
        std::cout << "the meshes\n";
        auto device = std::make_shared<StubGraphicsDevice>(StubGraphicsDevice::Options{.cpuBuffers = true,
            .keepIndexData = true});
        const auto mesh = createMeshFromGeometry(device, createSphereGeometry(1.0f, 48, 48));
        check(mesh != nullptr, "a sphere mesh is created");
        if (!mesh) {
            return;
        }
        const MeshLodChain chain = generateMeshLods(device.get(), mesh);
        check(chain.levelCount() >= 3, "it yields levels: " + std::to_string(chain.levelCount()));
        check(chain.meshes[0] == mesh && chain.errors[0] == 0.0f, "[0] is the source");
        bool shared = true;
        for (size_t level = 1; level < chain.levelCount(); ++level) {
            const auto& lod = chain.meshes[level];
            const Primitive primitive = lod->getPrimitive(0);
            const auto ib = lod->getIndexBuffer(0);
            shared = shared && lod->getVertexBuffer() == mesh->getVertexBuffer() &&
                lod->aabb().sameAs(mesh->aabb()) && primitive.indexed &&
                primitive.count == chain.triangleCounts[level] * 3 && ib && ib->format() == INDEXFORMAT_UINT16 &&
                ib->storage().size() == static_cast<size_t>(primitive.count) * 2 &&
                chain.triangleCounts[level] < chain.triangleCounts[level - 1];
        }
        check(shared, "each level shares the vertex buffer and bounds, with 16-bit indices of its own");

        MeshLodCache cache;
        const MeshLodChain first = cache.chainFor(device.get(), mesh, MeshLodOptions{});
        const MeshLodChain again = cache.chainFor(device.get(), mesh, MeshLodOptions{});
        check(first.meshes[0] == mesh && first.meshes[1] == again.meshes[1] && cache.size() == 1,
            "the cache hands the same chain back for the same mesh and options, the source as [0]");
        MeshLodOptions fewer;
        fewer.maxLevels = 1;
        const MeshLodChain other = cache.chainFor(device.get(), mesh, fewer);
        const MeshLodChain firstAgain = cache.chainFor(device.get(), mesh, MeshLodOptions{});
        check(other.levelCount() == 2 && cache.size() == 2 && firstAgain.meshes[1] == first.meshes[1],
            "other options make a chain of their own and keep the first (no thrashing)");
        cache.erase(mesh->id());
        check(cache.size() == 0, "erase forgets a mesh's chains");

        // The cache keeps the levels, never the source: a borrowed source may go away first.
        std::weak_ptr<Mesh> watched;
        {
            const auto transient = createMeshFromGeometry(device, createSphereGeometry(1.0f, 32, 32));
            watched = transient;
            check(cache.chainFor(device.get(), transient, MeshLodOptions{}).levelCount() >= 2,
                "a transient mesh gets levels");
        }
        check(watched.expired() && cache.size() == 1, "the cache does not keep its source alive");

        // Offsets into the index data: a primitive starting past index 0 simplifies as the same
        // triangles at 0; one starting before its data, or not a whole number of triangles, is refused.
        const auto& sourceIndices = mesh->getIndexBuffer(0);
        const Primitive whole = mesh->getPrimitive(0);
        const IndexFormat sourceFormat = sourceIndices->format();
        std::vector<uint8_t> shifted(3 * static_cast<size_t>(indexFormatBytes(sourceFormat)), 0);
        shifted.insert(shifted.end(), sourceIndices->storage().begin(), sourceIndices->storage().end());
        const auto shiftedMesh = std::make_shared<Mesh>();
        shiftedMesh->setVertexBuffer(mesh->getVertexBuffer());
        shiftedMesh->setIndexBuffer(device->createIndexBuffer(sourceFormat, whole.count + 3, shifted), 0);
        Primitive offset = whole;
        offset.base = 3;
        shiftedMesh->setPrimitive(offset, 0);
        shiftedMesh->setAabb(mesh->aabb());
        const MeshLodChain shiftedChain = generateMeshLods(device.get(), shiftedMesh);
        check(shiftedChain.triangleCounts == chain.triangleCounts,
            "a primitive with a base past 0 simplifies as the same triangles at 0");
        offset.base = -3;
        shiftedMesh->setPrimitive(offset, 0);
        check(generateMeshLods(device.get(), shiftedMesh).levelCount() == 1, "a negative base is refused");
        offset.base = 3;
        offset.count = whole.count - 1;
        shiftedMesh->setPrimitive(offset, 0);
        check(generateMeshLods(device.get(), shiftedMesh).levelCount() == 1,
            "a count that is not whole triangles is refused");

        // More vertices than 16 bits index: the levels take 32-bit indices.
        const auto dense = createMeshFromGeometry(device, createSphereGeometry(1.0f, 300, 300));
        MeshLodOptions one;
        one.maxLevels = 1;
        const MeshLodChain denseChain = dense ? generateMeshLods(device.get(), dense, one) : MeshLodChain{};
        check(dense && dense->getVertexBuffer()->numVertices() > 65535 && denseChain.levelCount() == 2 &&
                  denseChain.meshes[1]->getIndexBuffer(0)->format() == INDEXFORMAT_UINT32,
            "a mesh of more than 65535 vertices gets 32-bit level indices");

        // Vertex layouts the simplifier cannot read in place: floats at odd offsets in a 27-byte
        // vertex, and a 300-byte vertex (past its 256-byte stride limit). Both are repacked, so
        // each chain is exactly the one simplified from tightly interleaved floats.
        const PrimitiveGeometry layoutSphere = createSphereGeometry(1.0f, 48, 48);
        const std::vector<float> tight = interleave(layoutSphere);
        const std::vector<uint32_t> layoutIndices(layoutSphere.indices.begin(), layoutSphere.indices.end());
        const auto oracle = simplifyLodChain(tight.data(), sizeof(float) * 6, tight.data() + 3, sizeof(float) * 6,
            layoutSphere.positions.size() / 3, layoutIndices, MeshLodOptions{});
        struct Layout { uint32_t stride, positionOffset, normalOffset; const char* what; };
        for (const Layout layout : {Layout{27, 1, 14, "an unaligned 27-byte vertex"},
                 Layout{300, 8, 280, "a 300-byte vertex"}}) {
            const auto odd = sphereWithLayout(device, layoutSphere, *mesh, layout.stride, layout.positionOffset,
                layout.normalOffset);
            const MeshLodChain oddChain = generateMeshLods(device.get(), odd);
            bool same = oracle.size() > 1 && oddChain.levelCount() == oracle.size();
            for (size_t level = 1; same && level < oracle.size(); ++level) {
                same = levelIndices(*oddChain.meshes[level]) == oracle[level].indices &&
                    near(oddChain.errors[level], oracle[level].error, 1e-6f);
            }
            check(same, std::string(layout.what) + " is repacked and simplifies as tight floats, normals included");
        }

        // A mesh whose vertices are not on the CPU cannot be simplified.
        auto noIndices = std::make_shared<StubGraphicsDevice>(StubGraphicsDevice::Options{.cpuBuffers = true});
        const auto bare = createMeshFromGeometry(noIndices, createSphereGeometry(1.0f, 48, 48));
        check(bare && generateMeshLods(noIndices.get(), bare).levelCount() == 1,
            "a mesh whose indices are not on the CPU keeps its one level");
    }

    void checkBatching()
    {
        std::cout << "batching\n";
        auto device = std::make_shared<StubGraphicsDevice>(StubGraphicsDevice::Options{.cpuBuffers = true,
            .keepIndexData = true});
        auto engine = makeTestEngine<RenderComponentSystem>(device);
        constexpr int kGroup = 7;
        engine->batcher()->addGroup(BatchGroup(kGroup, "spheres", /*dynamic*/ false));
        auto material = std::make_shared<StandardMaterial>();
        std::vector<RenderComponent*> renders;
        for (int i = 0; i < 3; ++i) {
            auto owned = std::make_unique<Entity>();
            Entity* entity = owned.get();
            entity->setEngine(engine.get());
            engine->root()->addChild(std::move(owned));
            entity->setLocalPosition(static_cast<float>(i) * 3.0f, 0.0f, 0.0f);
            auto* render = static_cast<RenderComponent*>(entity->addComponent<RenderComponent>());
            render->setMaterial(material.get());
            render->setType("sphere");
            render->setBatchGroupId(kGroup);
            renders.push_back(render);
        }
        // The levels are instances of the component, in its batch group like the source.
        const RenderLods lods = generateRenderLods(*renders[2]);
        check(!lods.levels.empty() && lods.levels.front()->batchGroupId() == kGroup,
            "the third sphere's levels are in the batch group");
        engine->batcher()->prepare(engine->scene().get());

        std::vector<const MeshInstance*> batched;
        for (const auto& batch : engine->batcher()->batches()) {
            if (batch && batch->batchGroupId == kGroup) {
                batched.insert(batched.end(), batch->origMeshInstances.begin(), batch->origMeshInstances.end());
            }
        }
        const auto isBatched = [&batched](const MeshInstance* instance) {
            return std::find(batched.begin(), batched.end(), instance) != batched.end();
        };
        check(batched.size() == 2 && isBatched(renders[0]->meshInstances().front()) &&
                  isBatched(renders[1]->meshInstances().front()),
            "the two spheres without levels are merged");
        bool leftOut = true;
        for (const MeshInstance* instance : renders[2]->meshInstances()) {
            leftOut = leftOut && !isBatched(instance);
        }
        check(leftOut && renders[2]->meshInstances().size() == 1 + lods.levels.size(),
            "the sphere with levels is left out whole, its source and every level drawn on their own");
        engine->destroy();
    }

    void checkRenderComponent()
    {
        std::cout << "a render component\n";
        auto device = std::make_shared<StubGraphicsDevice>(StubGraphicsDevice::Options{.cpuBuffers = true,
            .keepIndexData = true});
        auto engine = makeTestEngine<RenderComponentSystem>(device);
        auto material = std::make_shared<StandardMaterial>();
        auto owned = std::make_unique<Entity>();
        Entity* entity = owned.get();
        entity->setEngine(engine.get());
        engine->root()->addChild(std::move(owned));
        entity->setLocalScale(2.0f, 2.0f, 2.0f);
        auto* render = static_cast<RenderComponent*>(entity->addComponent<RenderComponent>());
        render->setType("sphere");
        render->setMaterial(material.get());
        check(render->meshInstances().size() == 1, "a sphere is one mesh instance");
        MeshInstance* source = render->meshInstances().front();
        // A primitive's mesh is the component's; the instance only borrows it.
        const std::shared_ptr<Mesh> sourceMesh(std::shared_ptr<Mesh>{}, source->mesh());

        const RenderLods lods = generateRenderLods(*render);
        check(lods.sources.size() == 1 && lods.sources.front() == source, "the sphere is given levels");
        check(!lods.levels.empty() && render->meshInstances().size() == 1 + lods.levels.size(),
            "each level is a mesh instance of the component: " + std::to_string(lods.levels.size()));
        bool sameNode = true;
        bool handover = true;
        const MeshInstance* before = source;
        for (const MeshInstance* level : lods.levels) {
            sameNode = sameNode && level->node() == source->node() && level->material() == source->material() &&
                level->mesh() != source->mesh() &&
                level->mesh()->getVertexBuffer() == source->mesh()->getVertexBuffer();
            handover = handover && level->visibilityRange().fadeInStart == before->visibilityRange().fadeOutStart &&
                level->visibilityRange().fadeInEnd == before->visibilityRange().fadeOutEnd;
            before = level;
        }
        check(sameNode, "the levels draw the source's vertices on its node with its material");
        check(source->visibilityRange().limits() && handover && std::isinf(before->visibilityRange().fadeOutEnd),
            "each level fades in where the one before fades out, the last drawn to infinity");

        // The entity's scale of 2 doubles every switch distance against a scale of 1.
        const auto chain = generateMeshLods(device.get(), sourceMesh);
        const float radius = sourceMesh->aabb().halfExtents().length();
        const auto unscaled = lodVisibilityRanges(chain.errors, 1.0f, radius, LodDistanceOptions{});
        check(unscaled.size() == 1 + lods.levels.size() &&
                  near(source->visibilityRange().fadeOutStart, 2.0f * unscaled[0].fadeOutStart, 1e-3f),
            "the distances follow the entity's world scale");

        // Rescaled, the distances are worked out again without simplifying: a scale of 4 doubles
        // every switch of a scale of 2, and the levels still hand over to one another.
        check(lods.errors.size() == 1 && lods.errors[0] == chain.errors &&
                  lods.levelSources.size() == lods.levels.size(),
            "the result keeps each source's errors and which source each level belongs to");
        const VisibilityRange atTwo = source->visibilityRange();
        const VisibilityRange lastAtTwo = lods.levels.back()->visibilityRange();
        entity->setLocalScale(4.0f, 4.0f, 4.0f);
        updateRenderLodDistances(*render, lods, LodDistanceOptions{});
        bool rescaled = near(source->visibilityRange().fadeOutStart, 2.0f * atTwo.fadeOutStart, 1e-3f) &&
            near(lods.levels.back()->visibilityRange().fadeInStart, 2.0f * lastAtTwo.fadeInStart, 1e-3f);
        before = source;
        for (const MeshInstance* level : lods.levels) {
            rescaled = rescaled && level->visibilityRange().fadeInStart == before->visibilityRange().fadeOutStart;
            before = level;
        }
        check(rescaled && render->meshInstances().size() == 1 + lods.levels.size(),
            "updateRenderLodDistances follows a new scale, adding no instance");
        LodDistanceOptions coarser;
        coarser.pixelError = 4.0f;
        updateRenderLodDistances(*render, lods, coarser);
        check(source->visibilityRange().fadeOutStart < 2.0f * atTwo.fadeOutStart,
            "a larger pixel error brings every switch nearer");
        entity->setLocalScale(2.0f, 2.0f, 2.0f);
        updateRenderLodDistances(*render, lods, LodDistanceOptions{});
        check(source->visibilityRange() == atTwo && lods.levels.back()->visibilityRange() == lastAtTwo,
            "back at the first scale and options, the first distances come back exactly");

        const RenderLods again = generateRenderLods(*render);
        check(again.sources.empty() && again.levels.empty(), "a second call leaves the ranged instances alone");

        removeRenderLods(*render, lods);
        check(render->meshInstances().size() == 1 && render->meshInstances().front() == source &&
                  !source->visibilityRange().limits(),
            "the undo removes the levels and gives the source back its unlimited range");

        // An entity clone keeps its levels sharing ONE skin, its own.
        auto skin = std::make_shared<Skin>(std::vector<Matrix4>{Matrix4::identity()},
            std::vector<std::string>{"Bone"});
        auto skinInstance = std::make_shared<SkinInstance>(skin);
        skinInstance->setBones({entity});
        source->setSkinInstance(skinInstance);
        // Per-instance clipping and render style the component does not have.
        const Plane clipPlane(Vector3(0.0f, 1.0f, 0.0f), 0.0f);
        source->setClippingPlanes(std::span<const Plane>(&clipPlane, 1));
        source->setRenderStyle(RENDERSTYLE_WIREFRAME);
        const RenderLods skinned = generateRenderLods(*render);
        bool sharesSkin = !skinned.levels.empty();
        bool keepsStyle = !skinned.levels.empty();
        for (const MeshInstance* level : skinned.levels) {
            sharesSkin = sharesSkin && level->skinInstanceShared() == skinInstance;
            keepsStyle = keepsStyle && level->clipping().planes().size() == 1 &&
                level->renderStyle() == RENDERSTYLE_WIREFRAME && level->mesh()->getIndexBuffer(1) != nullptr;
        }
        check(sharesSkin, "every level shares its source's skin instance");
        check(keepsStyle, "every level keeps its source's clipping and render style, with a wireframe of its own");

        Entity* clone = entity->clone();
        engine->root()->addChild(clone);
        const auto* cloneRender = clone->findComponent<RenderComponent>();
        const auto& cloned = cloneRender ? cloneRender->meshInstances() : std::vector<MeshInstance*>{};
        bool cloneShares = cloned.size() == 1 + skinned.levels.size();
        for (const MeshInstance* instance : cloned) {
            cloneShares = cloneShares && instance->skinInstance() && instance->skinInstance() != skinInstance.get() &&
                instance->skinInstance() == cloned.front()->skinInstance();
        }
        check(cloneShares, "an entity clone's levels share one skin instance of the clone's own");
        removeRenderLods(*render, skinned);
        source->setSkinInstance(nullptr);
        source->setClippingPlanes({});
        source->setRenderStyle(0);
        clone->destroy();
        engine->destroy();
    }
}

int main()
{
    std::cout << std::unitbuf;
    checkChain();
    checkDistances();
    checkMeshes();
    checkRenderComponent();
    checkBatching();
    return finish("mesh lods");
}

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
//   - the cache: one chain per mesh, made again for other options;
//   - a render component: one instance per level on the entity's node with complementary
//     ranges, a second call adding nothing, and the undo.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/components/render/renderLods.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/vertexBuffer.h"
#include "scene/geometry/meshLod.h"
#include "scene/materials/standardMaterial.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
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

    void checkChain()
    {
        std::cout << "the chain of a dense sphere\n";
        const PrimitiveGeometry sphere = createSphereGeometry(1.0f, 64, 64);
        const std::vector<float> vertices = interleave(sphere);
        const size_t vertexCount = sphere.positions.size() / 3;
        const std::vector<uint32_t> indices(sphere.indices.begin(), sphere.indices.end());
        MeshLodOptions options;
        options.maxLevels = 5;
        const auto chain = simplifyLodChain(vertices.data(), vertices.data() + 3, vertexCount, sizeof(float) * 6,
            indices, options);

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

        options.maxLevels = 0;
        check(simplifyLodChain(vertices.data(), vertices.data() + 3, vertexCount, sizeof(float) * 6, indices,
                  options).size() == 1, "maxLevels 0 makes the source alone");

        std::cout << "a cube\n";
        const PrimitiveGeometry box = createBoxGeometry();
        const std::vector<float> boxVertices = interleave(box);
        const std::vector<uint32_t> boxIndices(box.indices.begin(), box.indices.end());
        const auto boxChain = simplifyLodChain(boxVertices.data(), boxVertices.data() + 3,
            box.positions.size() / 3, sizeof(float) * 6, boxIndices, MeshLodOptions{});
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
        const MeshLodChain& first = cache.chainFor(device.get(), mesh, MeshLodOptions{});
        const MeshLodChain& again = cache.chainFor(device.get(), mesh, MeshLodOptions{});
        check(&first == &again && first.meshes[1] == again.meshes[1] && cache.size() == 1,
            "the cache hands the same chain back for the same mesh and options");
        MeshLodOptions fewer;
        fewer.maxLevels = 1;
        const MeshLodChain& other = cache.chainFor(device.get(), mesh, fewer);
        check(other.levelCount() == 2 && cache.size() == 1, "other options make the chain again");

        // A mesh whose vertices are not on the CPU cannot be simplified.
        auto noIndices = std::make_shared<StubGraphicsDevice>(StubGraphicsDevice::Options{.cpuBuffers = true});
        const auto bare = createMeshFromGeometry(noIndices, createSphereGeometry(1.0f, 48, 48));
        check(bare && generateMeshLods(noIndices.get(), bare).levelCount() == 1,
            "a mesh whose indices are not on the CPU keeps its one level");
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

        const RenderLods again = generateRenderLods(*render);
        check(again.sources.empty() && again.levels.empty(), "a second call leaves the ranged instances alone");

        removeRenderLods(*render, lods);
        check(render->meshInstances().size() == 1 && render->meshInstances().front() == source &&
                  !source->visibilityRange().limits(),
            "the undo removes the levels and gives the source back its unlimited range");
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
    return finish("mesh lods");
}

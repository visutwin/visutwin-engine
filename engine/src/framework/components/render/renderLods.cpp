// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
#include "renderLods.h"

#include <algorithm>
#include <cstring>
#include <memory>

#include "framework/components/render/renderComponent.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"

namespace visutwin::canvas
{
    namespace
    {
        // The largest axis scale of a matrix's basis.
        float largestAxisScale(const Matrix4& matrix)
        {
            return std::max({Vector3(matrix.getColumn(0)).length(), Vector3(matrix.getColumn(1)).length(),
                Vector3(matrix.getColumn(2)).length()});
        }

        // The largest axis scale among a hardware-instanced mesh's instance matrices, or 1 when
        // they are not on the CPU to read.
        float largestInstanceScale(const MeshInstance& instance)
        {
            const auto& buffer = instance.instancingData().vertexBuffer;
            const auto& format = buffer ? buffer->format() : nullptr;
            if (!format || buffer->storage().empty()) {
                return 1.0f;
            }
            const auto stride = static_cast<size_t>(format->size());
            if (stride < sizeof(Matrix4)) {
                return 1.0f;
            }
            const auto& storage = buffer->storage();
            const size_t count = std::min(static_cast<size_t>(std::max(instance.instancingData().count, 0)),
                storage.size() / stride);
            float largest = 0.0f;
            for (size_t i = 0; i < count; ++i) {
                Matrix4 matrix;
                std::memcpy(&matrix, storage.data() + i * stride, sizeof(Matrix4));
                largest = std::max(largest, largestAxisScale(matrix));
            }
            return count > 0 ? largest : 1.0f;
        }
    }

    RenderLods generateRenderLods(RenderComponent& render, const RenderLodOptions& options, MeshLodCache* cache)
    {
        RenderLods result;
        Entity* entity = render.entity();
        GraphicsDevice* device = entity && entity->engine() ? entity->engine()->graphicsDevice().get() : nullptr;
        if (!entity || !device) {
            return result;
        }
        MeshLodCache local;
        MeshLodCache& chains = cache ? *cache : local;
        // A copy: adding the levels changes the component's list.
        const std::vector<MeshInstance*> instances = render.meshInstances();
        for (MeshInstance* source : instances) {
            // The same exclusions as an entity clone's, plus screen-space instances.
            if (!source || !source->mesh() || source->visibilityRange().limits() || source->gsplatInstance() ||
                source->particleEmitter() || source->storageDrawCount() > 0 || source->screenSpace()) {
                continue;
            }
            // A borrowed mesh (a primitive's, owned by its components) is handed on without its
            // ownership; the cache keeps only the levels, never the source.
            std::shared_ptr<Mesh> mesh = source->meshShared()
                ? source->meshShared() : std::shared_ptr<Mesh>(std::shared_ptr<Mesh>{}, source->mesh());
            const MeshLodChain chain = chains.chainFor(device, mesh, options.simplify);
            if (chain.levelCount() < 2) {
                continue;
            }

            // The largest axis scale of the node the instance is drawn on, which scales a
            // level's error on screen.
            GraphNode* node = source->node() ? source->node() : entity;
            float worldScale = largestAxisScale(node->worldTransform());
            const BoundingBox& bounds = mesh->aabb();
            float radius = bounds.halfExtents().length();
            // A hardware-instanced mesh measures each instance from its own ORIGIN, not the
            // centre of its bounds, so the surface can be nearer by the bounds' offset too; and
            // each instance's own scale magnifies the error.
            const bool perInstance = source->instancingData().vertexBuffer != nullptr;
            if (perInstance) {
                radius += bounds.center().length();
                worldScale *= largestInstanceScale(*source);
            }
            std::vector<VisibilityRange> ranges = lodVisibilityRanges(chain.errors, worldScale, radius,
                options.distances);
            for (VisibilityRange& range : ranges) {
                range.perInstance = perInstance;
            }

            source->setVisibilityRange(ranges[0]);
            result.sources.push_back(source);
            for (size_t level = 1; level < chain.levelCount(); ++level) {
                auto instance = source->cloneWithMesh(source->node(), chain.meshes[level]);
                if (!instance) {
                    continue;
                }
                instance->setVisibilityRange(ranges[level]);
                if (MeshInstance* added = render.addMeshInstance(std::move(instance))) {
                    // The component gives a new instance ITS clipping and render style; a level
                    // keeps its source's, which may have been set on the instance itself (the
                    // setter also builds the level's own wireframe).
                    added->setClipping(source->clipping());
                    added->setRenderStyle(source->renderStyle());
                    result.levels.push_back(added);
                    result.levelNumbers.push_back(static_cast<int>(level));
                }
            }
        }
        return result;
    }

    void removeRenderLods(RenderComponent& render, const RenderLods& lods)
    {
        for (const MeshInstance* level : lods.levels) {
            render.removeMeshInstance(level);
        }
        const auto& current = render.meshInstances();
        for (MeshInstance* source : lods.sources) {
            if (std::find(current.begin(), current.end(), source) != current.end()) {
                source->setVisibilityRange(VisibilityRange{});
            }
        }
    }
}

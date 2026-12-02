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

        // The ranges of `source`'s levels for a chain with `errors`, at the scale its node and
        // instances are drawn at NOW.
        std::vector<VisibilityRange> sourceRanges(MeshInstance& source, GraphNode* fallbackNode,
            const std::vector<float>& errors, const LodDistanceOptions& options)
        {
            // The largest axis scale of the node the instance is drawn on, which scales a
            // level's error on screen.
            GraphNode* node = source.node() ? source.node() : fallbackNode;
            float worldScale = node ? largestAxisScale(node->worldTransform()) : 1.0f;
            const BoundingBox& bounds = source.mesh()->aabb();
            float radius = bounds.halfExtents().length();
            // A hardware-instanced mesh measures each instance from its own ORIGIN, not the
            // centre of its bounds, so the surface can be nearer by the bounds' offset too; and
            // each instance's own scale magnifies the error.
            const bool perInstance = source.instancingData().vertexBuffer != nullptr;
            if (perInstance) {
                radius += bounds.center().length();
                worldScale *= largestInstanceScale(source);
            }
            std::vector<VisibilityRange> ranges = lodVisibilityRanges(errors, worldScale, radius, options);
            for (VisibilityRange& range : ranges) {
                range.perInstance = perInstance;
            }
            return ranges;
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

            const std::vector<VisibilityRange> ranges = sourceRanges(*source, entity, chain.errors,
                options.distances);
            const auto sourceIndex = static_cast<int>(result.sources.size());
            source->setVisibilityRange(ranges[0]);
            result.sources.push_back(source);
            result.errors.push_back(chain.errors);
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
                    result.levelSources.push_back(sourceIndex);
                }
            }
        }
        return result;
    }

    void updateRenderLodDistances(RenderComponent& render, const RenderLods& lods, const LodDistanceOptions& options)
    {
        // Only what is still the component's: a level or source removed since is not touched.
        const auto& current = render.meshInstances();
        const auto owned = [&current](const MeshInstance* instance) {
            return std::find(current.begin(), current.end(), instance) != current.end();
        };
        std::vector<std::vector<VisibilityRange>> ranges(lods.sources.size());
        for (size_t i = 0; i < lods.sources.size() && i < lods.errors.size(); ++i) {
            MeshInstance* source = lods.sources[i];
            if (!source || !source->mesh() || !owned(source)) {
                continue;
            }
            ranges[i] = sourceRanges(*source, render.entity(), lods.errors[i], options);
            source->setVisibilityRange(ranges[i][0]);
        }
        for (size_t j = 0; j < lods.levels.size() && j < lods.levelSources.size() && j < lods.levelNumbers.size(); ++j) {
            const auto sourceIndex = static_cast<size_t>(lods.levelSources[j]);
            const auto number = static_cast<size_t>(lods.levelNumbers[j]);
            if (sourceIndex >= ranges.size() || number >= ranges[sourceIndex].size() || !owned(lods.levels[j])) {
                continue;
            }
            lods.levels[j]->setVisibilityRange(ranges[sourceIndex][number]);
        }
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

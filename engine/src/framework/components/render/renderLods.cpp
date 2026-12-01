// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
#include "renderLods.h"

#include <algorithm>
#include <memory>

#include "framework/components/render/renderComponent.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"

namespace visutwin::canvas
{
    RenderLods generateRenderLods(RenderComponent& render, const RenderLodOptions& options, MeshLodCache* cache)
    {
        RenderLods result;
        Entity* entity = render.entity();
        GraphicsDevice* device = entity && entity->engine() ? entity->engine()->graphicsDevice().get() : nullptr;
        if (!entity || !device) {
            return result;
        }
        // The largest axis scale of the entity, which scales a level's error on screen.
        const Matrix4& world = entity->worldTransform();
        const float worldScale = std::max({Vector3(world.getColumn(0)).length(), Vector3(world.getColumn(1)).length(),
            Vector3(world.getColumn(2)).length()});

        MeshLodCache local;
        MeshLodCache& chains = cache ? *cache : local;
        // A copy: adding the levels changes the component's list.
        const std::vector<MeshInstance*> instances = render.meshInstances();
        for (MeshInstance* source : instances) {
            if (!source || !source->mesh() || source->visibilityRange().limits() || source->gsplatInstance() ||
                source->particleEmitter() || source->screenSpace()) {
                continue;
            }
            // A borrowed mesh is handed on without its ownership: only the levels are kept.
            std::shared_ptr<Mesh> mesh = source->meshShared()
                ? source->meshShared() : std::shared_ptr<Mesh>(std::shared_ptr<Mesh>{}, source->mesh());
            const MeshLodChain& chain = chains.chainFor(device, mesh, options.simplify);
            if (chain.levelCount() < 2) {
                continue;
            }

            const float radius = mesh->aabb().halfExtents().length();
            std::vector<VisibilityRange> ranges = lodVisibilityRanges(chain.errors, worldScale, radius,
                options.distances);
            // A hardware-instanced mesh measures each instance on its own.
            const bool perInstance = source->instancingData().vertexBuffer != nullptr;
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

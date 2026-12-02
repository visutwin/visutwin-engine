// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.03.2026
//
#pragma once

#include <memory>
#include <vector>

#include "batchGroup.h"
#include "skinBatchInstance.h"
#include "scene/graphNode.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "core/shape/boundingBox.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/vertexBuffer.h"

namespace visutwin::canvas
{
    /**
     * The combined mesh replacing the originals, which stay hidden until BatchManager::destroy().
     * A dynamic batch has a per-frame palette and refreshes its bounds from the originals.
     */
    class Batch
    {
    public:
        int batchGroupId = BatchGroup::NOID;

        bool dynamic = false;

        std::vector<MeshInstance*> origMeshInstances;

        std::unique_ptr<MeshInstance> meshInstance;

        /** Null for a static batch. */
        std::unique_ptr<SkinBatchInstance> skinBatchInstance;

        std::shared_ptr<Mesh> mesh;
        std::shared_ptr<VertexBuffer> vertexBuffer;
        std::shared_ptr<IndexBuffer> indexBuffer;

        /** Identity node: geometry is world space (static) or local with a palette (dynamic). */
        GraphNode node;

        /** Dynamic batches only. */
        void updateBoundingBox()
        {
            if (origMeshInstances.empty() || !meshInstance) return;
            BoundingBox aabb = origMeshInstances[0]->aabb();
            for (size_t i = 1; i < origMeshInstances.size(); ++i) {
                aabb.add(origMeshInstances[i]->aabb());
            }
            meshInstance->setCustomAabb(aabb);
        }
    };
}

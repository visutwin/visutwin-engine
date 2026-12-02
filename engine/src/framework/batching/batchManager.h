// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2025
//
#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "batch.h"
#include "batchGroup.h"
#include "scene/layer.h"

namespace visutwin::canvas
{
    class ComponentRegistry;
    class GraphicsDevice;
    class Scene;

    /**
     * Merges mesh instances that share a material into one mesh drawn in one call: static (baked
     * to world space) or dynamic (local space plus a per-frame matrix palette, SkinBatchInstance).
     * addGroup(), tag RenderComponents with setBatchGroupId(), prepare(); destroy() restores.
     */
    class BatchManager
    {
    public:
        explicit BatchManager(GraphicsDevice* device);
        /// Unlists its batch mesh instances from the registry, whose shadow passes would otherwise
        /// keep pointers into freed batches.
        ~BatchManager();

        void addGroup(const BatchGroup& group);

        /** Removes a group and destroys its batches. */
        void removeGroup(int groupId);

        /**
         * Builds batches for every registered group. With a scene the batch mesh instances join
         * their layers; without one the caller adds them.
         */
        void prepare(Scene* scene = nullptr);

        /** Rebuilds only these groups' batches; prepare() is this over every group. */
        void generate(Scene* scene, const std::vector<int>& groupIds);

        /** updateAll() rebuilds it next frame, but only once prepare() has run. */
        void markGroupDirty(int groupId);

        /**
         * Some of a group's SOURCE instances are about to go away. Its batches hold raw pointers to
         * them, so they are destroyed NOW and the group is rebuilt by updateAll().
         */
        void sourcesLeaving(int groupId);

        const std::vector<int>& dirtyGroups() const { return _dirtyGroups; }

        /** Destroys all batches and shows the originals again; with a scene, unlists the batches. */
        void destroy(Scene* scene = nullptr);

        /** Per frame from Engine::update: rebuilds dirty groups and refreshes dynamic batches. */
        void updateAll();

        const std::vector<std::unique_ptr<Batch>>& batches() const { return _batches; }

        /** Null if not found. */
        const BatchGroup* getGroupById(int groupId) const;

    private:
        /** A static batch: vertices transformed to world space, indices remapped. */
        std::unique_ptr<Batch> createBatch(const std::vector<MeshInstance*>& meshInstances,
                                            int batchGroupId);

        /** A dynamic batch: local-space vertices with a bone index into the palette (Metal slot 6). */
        std::unique_ptr<Batch> createDynamicBatch(const std::vector<MeshInstance*>& meshInstances,
                                                   int batchGroupId);

        void destroyGroups(Scene* scene, const std::vector<int>& groupIds);

        GraphicsDevice* _device;
        /// Null until the app has prepared once, so a group added during setup is not built early.
        Scene* _scene = nullptr;
        std::vector<int> _dirtyGroups;
        std::unordered_map<int, BatchGroup> _groups;
        std::vector<std::unique_ptr<Batch>> _batches;

        // Where the batch instances are listed for the shadow passes: they belong to no
        // RenderComponent, so a render-component sweep would miss them.
        ComponentRegistry* _batchRegistry = nullptr;
    };
}

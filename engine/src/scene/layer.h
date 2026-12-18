// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <algorithm>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

#include "cullVersion.h"
#include "meshInstance.h"

namespace visutwin::canvas
{
    /**
     * A renderable subset of the scene (mesh instances, lights, cameras) with its render settings,
     * ordered inside a LayerComposition.
     */
    class Layer
    {
    public:
        Layer(const std::string& name, int id): _id(id), _name(name) {}

        int id() const { return _id; }

        const std::string& name() const { return _name; }

        /// Appends the instances not already listed, in the order given.
        void addMeshInstances(const std::vector<MeshInstance*>& meshInstances)
        {
            CullVersion::bump();
            if (meshInstances.size() < kHashedBatch) {
                for (auto* meshInstance : meshInstances) {
                    if (meshInstance && std::find(_meshInstances.begin(), _meshInstances.end(), meshInstance) ==
                        _meshInstances.end()) {
                        _meshInstances.push_back(meshInstance);
                    }
                }
                return;
            }
            // A large batch: a linear search per instance is quadratic.
            std::unordered_set<MeshInstance*> listed(_meshInstances.begin(), _meshInstances.end());
            listed.reserve(_meshInstances.size() + meshInstances.size());
            _meshInstances.reserve(_meshInstances.size() + meshInstances.size());
            for (auto* meshInstance : meshInstances) {
                if (meshInstance && listed.insert(meshInstance).second) {
                    _meshInstances.push_back(meshInstance);
                }
            }
        }

        /// Removes the listed instances; the list may be this layer's own, which empties it.
        void removeMeshInstances(const std::vector<MeshInstance*>& meshInstances)
        {
            if (&meshInstances == &_meshInstances) {
                clearMeshInstances();
                return;
            }
            CullVersion::bump();
            if (meshInstances.size() < kHashedBatch) {
                std::erase_if(_meshInstances, [&](MeshInstance* meshInstance) {
                    return std::find(meshInstances.begin(), meshInstances.end(), meshInstance) != meshInstances.end();
                });
                return;
            }
            const std::unordered_set<MeshInstance*> removed(meshInstances.begin(), meshInstances.end());
            std::erase_if(_meshInstances, [&](MeshInstance* meshInstance) { return removed.contains(meshInstance); });
        }

        void clearMeshInstances()
        {
            CullVersion::bump();
            _meshInstances.clear();
        }

        const std::vector<MeshInstance*>& meshInstances() const { return _meshInstances; }

        /// Sort modes of the opaque and transparent sublayers (MATERIALMESH and BACK2FRONT).
        SortMode opaqueSortMode() const { return _opaqueSortMode; }
        void setOpaqueSortMode(const SortMode value) { _opaqueSortMode = value; }

        SortMode transparentSortMode() const { return _transparentSortMode; }
        void setTransparentSortMode(const SortMode value) { _transparentSortMode = value; }

        /**
         * Strict weak ordering used under SORTMODE_CUSTOM; null leaves the order alone. The sort
         * distance is computed before it runs.
         */
        using SortCallback = std::function<bool(const MeshInstance*, const MeshInstance*)>;
        const SortCallback& customSortCallback() const { return _customSortCallback; }
        void setCustomSortCallback(SortCallback callback) { _customSortCallback = std::move(callback); }

        bool enabled() const { return _enabled; }
        void setEnabled(const bool value) { _enabled = value; _dirtyComposition = true; }

        bool clearColorBuffer() const { return _clearColorBuffer; }
        void setClearColorBuffer(const bool value) { _clearColorBuffer = value; _dirtyComposition = true; }

        bool clearDepthBuffer() const { return _clearDepthBuffer; }
        void setClearDepthBuffer(const bool value) { _clearDepthBuffer = value; _dirtyComposition = true; }

        bool clearStencilBuffer() const { return _clearStencilBuffer; }
        void setClearStencilBuffer(const bool value) { _clearStencilBuffer = value; _dirtyComposition = true; }

        /// Weighted blended OIT for the transparent sublayer (RenderPassOit): every material is
        /// composited as normal alpha blending, and a camera drawing the layer requests its scene
        /// depth map. Changing it rebuilds the frame's passes, not the culling.
        bool orderIndependentTransparency() const { return _orderIndependentTransparency; }
        void setOrderIndependentTransparency(const bool value) { _orderIndependentTransparency = value; }

        bool dirtyComposition() const { return _dirtyComposition; }
        void setDirtyComposition(const bool value) { _dirtyComposition = value; }

    private:
        // Batches from this size are matched through a hash set instead of a linear search.
        static constexpr size_t kHashedBatch = 16;

        int _id;

        std::string _name;
        std::vector<MeshInstance*> _meshInstances;
        SortMode _opaqueSortMode = SortMode::SORTMODE_MATERIALMESH;
        SortMode _transparentSortMode = SortMode::SORTMODE_BACK2FRONT;
        SortCallback _customSortCallback;

        bool _enabled = true;
        bool _clearColorBuffer = false;
        bool _clearDepthBuffer = false;
        bool _clearStencilBuffer = false;
        bool _orderIndependentTransparency = false;
        bool _dirtyComposition = false;
    };
}

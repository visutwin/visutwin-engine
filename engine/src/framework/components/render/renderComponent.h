// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.09.2025
//
#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <scene/cullVersion.h>
#include <scene/meshInstance.h>
#include <scene/constants.h>

#include "framework/components/component.h"

namespace visutwin::canvas
{
    class BatchManager;

    struct RenderComponentData
    {
    };

    /**
     * Renders a built-in primitive (setType) or a list of mesh instances.
     */
    class RenderComponent : public Component
    {
    public:
        RenderComponent(IComponentSystem* system, Entity* entity);
        ~RenderComponent() override;

        void initializeComponentData() override {};

        const std::vector<MeshInstance*>& meshInstances() const;
        MeshInstance* addMeshInstance(std::unique_ptr<MeshInstance> meshInstance);
        /// Found by address (never dereferenced); false when the component owns no such instance.
        bool removeMeshInstance(const MeshInstance* meshInstance);
        void clearMeshInstances();

        const std::vector<int>& layers() const { return _layers; }
        void setLayers(const std::vector<int>& layers)
        {
            if (layers != _layers) {
                CullVersion::bump();
            }
            _layers = layers;
        }

        const std::string& type() const { return _type; }
        void setType(const std::string& type);

        Material* material() const { return _material; }
        void setMaterial(Material* material);

        bool receiveShadows() const { return _receiveShadows; }
        void setReceiveShadows(bool value);

        bool castShadows() const { return _castShadows; }
        void setCastShadows(bool value);

        /// A bounds box in each instance's node space replacing their derived bounds
        /// (MeshInstance::setLocalCustomAabb), for current and later instances; empty clears it.
        const std::optional<BoundingBox>& customAabb() const { return _customAabb; }
        void setCustomAabb(const std::optional<BoundingBox>& aabb);

        /// Applies to current and later mesh instances.
        int renderStyle() const { return _renderStyle; }
        void setRenderStyle(int style);

        void cloneFrom(const Component* source) override;
        void resolveClonedReferences(const Component* source, const CloneNodeMap& map) override;

        /**
         * World-space planes clipping the mesh instances (copied, at most ClipPlanes::kMaxPlanes),
         * replacing any set on the instances directly, for current and later instances. A clipped
         * instance is not batched: its batch group is rebuilt when clipping comes or goes.
         */
        void setClippingPlanes(std::span<const Plane> planes);
        const std::vector<Plane>& clippingPlanes() const { return _clip.planes(); }
        void setClipIntersection(bool value);
        bool clipIntersection() const { return _clip.intersection(); }

        int batchGroupId() const { return _batchGroupId; }
        /// Leaving a group tears its batches down at once (they point at these instances).
        void setBatchGroupId(int id);

        void onEnable() override;
        void onDisable() override;


    private:
        void rebuildPrimitiveMesh();
        BatchManager* batcher() const;
        void rebuildMeshInstanceView() const;
        /// Rebuilds the batch group when this changes whether any instance is clipped.
        void applyClipping();


        std::vector<std::unique_ptr<MeshInstance>> _meshInstances;
        mutable std::vector<MeshInstance*> _meshInstanceView;
        mutable bool _meshInstanceViewDirty = true;
        std::vector<std::shared_ptr<Mesh>> _ownedMeshes;
        std::string _type;
        Material* _material = nullptr;

        bool _receiveShadows = true;
        bool _castShadows = true;
        std::optional<BoundingBox> _customAabb;
        int _renderStyle = 0;  // RENDERSTYLE_SOLID
        int _batchGroupId = -1;  // BatchGroup::NOID
        ClipPlanes _clip;

        // LAYERID_WORLD.
        std::vector<int> _layers = {1};
    };
}

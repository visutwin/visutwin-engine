// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2025
//
#include "batchManager.h"

#include "framework/components/componentRegistry.h"
#include "framework/parsers/packedVertex.h"
#include "batchSplit.h"
#include "skinBatchInstance.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <unordered_map>

#include "framework/components/render/renderComponent.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/indexBuffer.h"
#include "scene/composition/layerComposition.h"
#include "scene/graphNode.h"
#include "scene/materials/material.h"
#include "scene/meshInstance.h"
#include "scene/scene.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{




    /// PackedVertex plus a float bone index: the instance's slot in the dynamic batch's palette.
    struct DynamicBatchVertex
    {
        float px, py, pz;       // position
        float nx, ny, nz;       // normal
        float u, v;             // uv0
        float tx, ty, tz, tw;   // tangent + handedness
        float u1, v1;           // uv1
        float boneIndex;        // mesh instance index into palette
    };

    static_assert(sizeof(DynamicBatchVertex) == 60, "DynamicBatchVertex must be 60 bytes (15 floats)");

    // createDynamicBatch copies a PackedVertex into the front of a DynamicBatchVertex
    // with one memcpy, which needs the two leading layouts to be identical.
#define VT_SAME_OFFSET(field) \
    static_assert(offsetof(PackedVertex, field) == offsetof(DynamicBatchVertex, field), \
        "DynamicBatchVertex must start with PackedVertex's layout (" #field ")")
    VT_SAME_OFFSET(px); VT_SAME_OFFSET(py); VT_SAME_OFFSET(pz);
    VT_SAME_OFFSET(nx); VT_SAME_OFFSET(ny); VT_SAME_OFFSET(nz);
    VT_SAME_OFFSET(u);  VT_SAME_OFFSET(v);
    VT_SAME_OFFSET(tx); VT_SAME_OFFSET(ty); VT_SAME_OFFSET(tz); VT_SAME_OFFSET(tw);
    VT_SAME_OFFSET(u1); VT_SAME_OFFSET(v1);
#undef VT_SAME_OFFSET
    static_assert(offsetof(DynamicBatchVertex, boneIndex) == sizeof(PackedVertex),
        "boneIndex must follow the PackedVertex prefix");

    static_assert(sizeof(PackedVertex) == kPackedVertexStride,
        "batchSplit's packed stride must be the struct the merge paths read");

    namespace
    {
        /**
         * Both merge loops reinterpret the source buffer as `PackedVertex[]`, so refuse any other
         * layout (skinned, point cloud, custom) and any buffer too short for numVertices() strides.
         */
        bool isPackedVertexLayout(const VertexBuffer* vertexBuffer)
        {
            if (!vertexBuffer || !vertexBuffer->format()) {
                return false;
            }
            if (!formatIsPackedVertexLayout(*vertexBuffer->format())) {
                return false;
            }
            const size_t needed = static_cast<size_t>(vertexBuffer->numVertices()) * sizeof(PackedVertex);
            return vertexBuffer->storage().size() >= needed;
        }

        /// Logs the first instance that cannot merge: a rejected batch is otherwise invisible.
        bool listIsMergeable(const std::vector<MeshInstance*>& meshInstances)
        {
            for (const auto* mi : meshInstances) {
                const auto casterName = mi->node() ? mi->node()->name() : std::string("<no node>");
                const auto vertexBuffer = mi->mesh()->getVertexBuffer();
                if (!isPackedVertexLayout(vertexBuffer.get())) {
                    spdlog::warn("[BatchManager] Skipping batch: '{}' has a {}-byte vertex layout "
                                 "that is not the {}-byte packed one merging reads "
                                 "(position, normal, uv0, tangent, uv1)",
                                 casterName,
                                 vertexBuffer && vertexBuffer->format() ? vertexBuffer->format()->size() : 0,
                                 static_cast<int>(sizeof(PackedVertex)));
                    return false;
                }
                // The merged mesh is a triangle list, so a strip or fan would come out wrong.
                if (mi->mesh()->getPrimitive().type != PrimitiveType::PRIMITIVE_TRIANGLES) {
                    spdlog::warn("[BatchManager] Skipping batch: '{}' is primitive type {}, "
                                 "and merging produces triangle lists",
                                 casterName,
                                 static_cast<int>(mi->mesh()->getPrimitive().type));
                    return false;
                }
                if (mi->renderStyle() != RENDERSTYLE_SOLID) {
                    return false;
                }
            }
            return true;
        }

        BatchCandidate describeCandidate(MeshInstance* meshInstance)
        {
            BatchCandidate candidate;
            const auto vertexBuffer = meshInstance->mesh()->getVertexBuffer();
            candidate.formatBatchingHash = vertexBuffer && vertexBuffer->format()
                ? vertexBuffer->format()->batchingHash() : 0u;
            candidate.primitiveType = static_cast<int>(meshInstance->mesh()->getPrimitive().type);
            candidate.castShadow = meshInstance->castShadows();
            candidate.receiveShadow = meshInstance->receiveShadows();
            candidate.aabb = meshInstance->aabb();
            candidate.mask = meshInstance->mask();
            const auto& stencilFront = meshInstance->stencilFront();
            const auto& stencilBack = meshInstance->stencilBack();
            candidate.hasStencil = stencilFront || stencilBack;
            candidate.stencilFrontKey = stencilFront ? stencilFront->key() : 0u;
            candidate.stencilBackKey = stencilBack ? stencilBack->key() : 0u;
            candidate.drawBucket = meshInstance->drawBucket();
            candidate.drawOrder = meshInstance->drawOrder();
            return candidate;
        }

        // A source whose world transform mirrors it (negative determinant).
        bool sourceIsMirrored(const MeshInstance* meshInstance)
        {
            return meshInstance->node() && meshInstance->node()->worldScaleSign() < 0.0f;
        }

        // DEVIATION: a mirrored source is re-wound as it is merged (the batch draws with an identity
        // node) instead of splitting the batch by scale sign, so mirrored and plain sources share one.
        void appendSourceIndices(std::vector<uint32_t>& merged, const MeshInstance* meshInstance,
            const IndexBuffer* indexBuffer, const int vertexCount, const uint32_t vertexOffset)
        {
            const bool mirrored = sourceIsMirrored(meshInstance);
            if (indexBuffer && !indexBuffer->storage().empty()) {
                appendTriangleIndices(merged, indexBuffer->storage().data(),
                    indexFormatBytes(indexBuffer->format()),
                    indexBuffer->numIndices(), vertexCount, vertexOffset, mirrored);
            } else {
                appendTriangleIndices(merged, nullptr, 0, 0, vertexCount, vertexOffset, mirrored);
            }
        }

        // The per-draw state a batch takes from its first source; the split made every source agree.
        void copyBatchDrawState(MeshInstance& batchInstance, const MeshInstance& source)
        {
            batchInstance.setCastShadows(source.castShadows());
            batchInstance.setReceiveShadows(source.receiveShadows());
            batchInstance.setMask(source.mask());
            batchInstance.setStencil(source.stencilFront(), source.stencilBack());
            batchInstance.setDrawBucket(source.drawBucket());
            batchInstance.setDrawOrder(source.drawOrder());
        }
    }

    // -------------------------------------------------------------------------

    BatchManager::BatchManager(GraphicsDevice* device) : _device(device) {}

    void BatchManager::addGroup(const BatchGroup& group)
    {
        _groups[group.id] = group;
        // Picked up by updateAll only once prepare() has run.
        markGroupDirty(group.id);
    }

    void BatchManager::removeGroup(int groupId)
    {
        std::erase(_dirtyGroups, groupId);
        for (auto it = _batches.begin(); it != _batches.end(); ) {
            if ((*it)->batchGroupId == groupId) {
                for (auto* mi : (*it)->origMeshInstances) {
                    mi->setVisible(true);
                }
                it = _batches.erase(it);
            } else {
                ++it;
            }
        }
        _groups.erase(groupId);
    }

    const BatchGroup* BatchManager::getGroupById(int groupId) const
    {
        auto it = _groups.find(groupId);
        return it != _groups.end() ? &it->second : nullptr;
    }

    // -------------------------------------------------------------------------
    // ~BatchManager()
    // -------------------------------------------------------------------------
    BatchManager::~BatchManager()
    {
        if (!_batchRegistry) {
            return;
        }
        auto& listed = _batchRegistry->batchMeshInstances();
        for (const auto& batch : _batches) {
            if (batch && batch->meshInstance) {
                std::erase(listed, batch->meshInstance.get());
            }
        }
    }

    void BatchManager::prepare(Scene* scene)
    {
        std::vector<int> allGroups;
        allGroups.reserve(_groups.size());
        for (const auto& [groupId, group] : _groups) {
            (void)group;
            allGroups.push_back(groupId);
        }
        generate(scene, allGroups);
    }

    void BatchManager::sourcesLeaving(const int groupId)
    {
        if (groupId < 0 || _groups.find(groupId) == _groups.end()) {
            return;
        }
        const bool hasBatches = std::any_of(_batches.begin(), _batches.end(),
            [groupId](const std::unique_ptr<Batch>& batch) { return batch && batch->batchGroupId == groupId; });
        if (hasBatches) {
            destroyGroups(_scene, {groupId});
        }
        markGroupDirty(groupId);
    }

    void BatchManager::markGroupDirty(const int groupId)
    {
        if (std::find(_dirtyGroups.begin(), _dirtyGroups.end(), groupId) == _dirtyGroups.end()) {
            _dirtyGroups.push_back(groupId);
        }
    }

    void BatchManager::generate(Scene* scene, const std::vector<int>& groupIds)
    {
        if (groupIds.empty()) {
            return;
        }
        // Set only by a real prepare/generate, so a group registered during setup is not built early.
        if (scene) {
            _scene = scene;
        }
        std::erase_if(_dirtyGroups, [&groupIds](const int id) {
            return std::find(groupIds.begin(), groupIds.end(), id) != groupIds.end();
        });

        const auto inScope = [&groupIds](const int groupId) {
            return std::find(groupIds.begin(), groupIds.end(), groupId) != groupIds.end();
        };

        // 1. Destroy only these groups' batches; every other group keeps its own.
        destroyGroups(scene, groupIds);

        // 2. Collect mesh instances by (groupId, material).
        struct MaterialKey {
            int groupId;
            Material* material;
            bool operator==(const MaterialKey& o) const { return groupId == o.groupId && material == o.material; }
        };
        struct MaterialKeyHash {
            size_t operator()(const MaterialKey& k) const {
                auto h1 = std::hash<int>{}(k.groupId);
                auto h2 = std::hash<void*>{}(static_cast<void*>(k.material));
                return h1 ^ (h2 << 1);
            }
        };

        std::unordered_map<MaterialKey, std::vector<MeshInstance*>, MaterialKeyHash> groups;

        ComponentRegistry* const registry = scene ? scene->componentRegistry() : nullptr;
        for (auto* rc : instancesOf<RenderComponent>(registry)) {
            // active(), not enabled(): a disabled entity's meshes must not reappear in a batch.
            if (!rc || !rc->active()) continue;

            const int groupId = rc->batchGroupId();
            if (groupId < 0) continue;                     // Not tagged for batching.
            if (_groups.find(groupId) == _groups.end()) continue;  // Unknown group.
            if (!inScope(groupId)) continue;               // Another group's turn.

            // Whole-entity rule: an entity with a skinned or morphed instance contributes none (a merged
            // morph would stop moving silently). Clipped instances and ones with a visibility range are
            // excluded too: a batch has one block and one distance.
            std::vector<bool> deforms;
            deforms.reserve(rc->meshInstances().size());
            bool clipped = false;
            for (auto* mi : rc->meshInstances()) {
                const bool ownDraw = mi && (mi->clipped() || mi->visibilityRange().limits());
                deforms.push_back(mi && (mi->skinInstance() || mi->morphInstance() || ownDraw));
                clipped = clipped || ownDraw;
            }
            if (!entityIsBatchable(deforms)) {
                if (!clipped) {
                    spdlog::warn("[BatchManager] Skipping a render component in batch group {}: "
                                 "a skinned or morphed mesh instance cannot be merged, and "
                                 "excludes the whole entity when any of its "
                                 "instances deforms", groupId);
                }
                continue;
            }

            for (auto* mi : rc->meshInstances()) {
                if (!mi || !mi->mesh() || !mi->mesh()->getVertexBuffer()) continue;

                MaterialKey key{groupId, mi->material()};
                groups[key].push_back(mi);
            }
        }

        // 3. Build batches: splitBatchLists divides each (group, material) bucket by the batch rules.
        int batchCount = 0;
        int totalOrigMeshInstances = 0;
        for (auto& [key, meshInstances] : groups) {
            // DEVIATION: a lone mesh instance is left as it is rather than drawn through a merged copy.
            if (meshInstances.size() < 2) continue;

            const auto* group = getGroupById(key.groupId);
            const bool dynamic = group && group->dynamic;

            std::vector<BatchCandidate> candidates;
            candidates.reserve(meshInstances.size());
            for (auto* mi : meshInstances) {
                candidates.push_back(describeCandidate(mi));
            }

            const bool translucent = key.material && key.material->transparent();
            const auto lists = splitBatchLists(candidates,
                group ? group->maxAabbSize : 0.0f, dynamic, translucent);

            for (const auto& indices : lists) {
                if (indices.size() < 2) continue;  // A batch of one saves nothing (as above).

                std::vector<MeshInstance*> listInstances;
                listInstances.reserve(indices.size());
                for (const size_t index : indices) {
                    listInstances.push_back(meshInstances[index]);
                }

                std::unique_ptr<Batch> batch = dynamic
                    ? createDynamicBatch(listInstances, key.groupId)
                    : createBatch(listInstances, key.groupId);
                if (!batch) {
                    continue;
                }

                totalOrigMeshInstances += static_cast<int>(listInstances.size());
                batchCount++;

                if (scene && scene->layers()) {
                    if (group && !group->layers.empty()) {
                        for (int layerId : group->layers) {
                            auto layer = scene->layers()->getLayerById(layerId);
                            if (layer) {
                                layer->addMeshInstances({batch->meshInstance.get()});
                            }
                        }
                    } else {
                        // Default: the WORLD layer.
                        auto worldLayer = scene->layers()->getLayerById(1);
                        if (worldLayer) {
                            worldLayer->addMeshInstances({batch->meshInstance.get()});
                        }
                    }
                }

                if (registry) {
                    _batchRegistry = registry;
                    registry->batchMeshInstances().push_back(batch->meshInstance.get());
                }
                _batches.push_back(std::move(batch));
            }
        }

        if (batchCount > 0) {
            spdlog::info("[BatchManager] Created {} batches from {} mesh instances",
                         batchCount, totalOrigMeshInstances);
        }
    }

    // -------------------------------------------------------------------------
    // destroy()
    // -------------------------------------------------------------------------
    void BatchManager::destroy(Scene* scene)
    {
        destroyGroups(scene, {});
    }

    void BatchManager::destroyGroups(Scene* scene, const std::vector<int>& groupIds)
    {
        // An empty list means every group.
        const auto inScope = [&groupIds](const int groupId) {
            return groupIds.empty() ||
                std::find(groupIds.begin(), groupIds.end(), groupId) != groupIds.end();
        };

        for (auto& batch : _batches) {
            if (!inScope(batch->batchGroupId)) {
                continue;
            }
            if (scene && scene->layers() && batch->meshInstance) {
                const auto* group = getGroupById(batch->batchGroupId);
                if (group && !group->layers.empty()) {
                    for (int layerId : group->layers) {
                        auto layer = scene->layers()->getLayerById(layerId);
                        if (layer) {
                            layer->removeMeshInstances({batch->meshInstance.get()});
                        }
                    }
                } else {
                    auto worldLayer = scene->layers()->getLayerById(1);
                    if (worldLayer) {
                        worldLayer->removeMeshInstances({batch->meshInstance.get()});
                    }
                }
            }

            if (batch->meshInstance && _batchRegistry) {
                std::erase(_batchRegistry->batchMeshInstances(), batch->meshInstance.get());
            }

            for (auto* mi : batch->origMeshInstances) {
                mi->setVisible(true);
            }
        }
        std::erase_if(_batches, [&inScope](const std::unique_ptr<Batch>& batch) {
            return batch && inScope(batch->batchGroupId);
        });
    }

    // -------------------------------------------------------------------------
    // createBatch()
    // -------------------------------------------------------------------------
    std::unique_ptr<Batch> BatchManager::createBatch(
        const std::vector<MeshInstance*>& meshInstances, int batchGroupId)
    {
        if (meshInstances.empty() || !_device) return nullptr;
        if (!listIsMergeable(meshInstances)) return nullptr;

        // --- 1. Count total vertices and indices. ---
        int totalVertices = 0;
        int totalIndices = 0;
        for (auto* mi : meshInstances) {
            auto vb = mi->mesh()->getVertexBuffer();
            auto ib = mi->mesh()->getIndexBuffer();
            if (!vb) continue;

            totalVertices += vb->numVertices();
            if (ib) {
                totalIndices += ib->numIndices();
            } else {
                // Non-indexed: identity indices.
                totalIndices += vb->numVertices();
            }
        }

        if (totalVertices == 0) return nullptr;

        // --- 2. Allocate merged buffers. ---
        std::vector<PackedVertex> mergedVertices;
        mergedVertices.reserve(totalVertices);

        std::vector<uint32_t> mergedIndices;
        mergedIndices.reserve(totalIndices);

        BoundingBox mergedAabb;
        bool aabbInitialized = false;

        uint32_t vertexOffset = 0;

        // --- 3. Merge geometry. ---
        for (auto* mi : meshInstances) {
            auto vb = mi->mesh()->getVertexBuffer();
            auto ib = mi->mesh()->getIndexBuffer();
            if (!vb || vb->storage().empty()) continue;

            const int vertCount = vb->numVertices();
            const auto* srcVerts = reinterpret_cast<const PackedVertex*>(vb->storage().data());

            Matrix4 worldMatrix = Matrix4::identity();
            if (mi->node()) {
                worldMatrix = mi->node()->worldTransform();
            }

            Matrix4 normalMatrix = worldMatrix.inverse().transpose();

            for (int i = 0; i < vertCount; i++) {
                PackedVertex v = srcVerts[i];

                Vector3 pos = worldMatrix.transformPoint(Vector3(v.px, v.py, v.pz));
                v.px = pos.getX(); v.py = pos.getY(); v.pz = pos.getZ();

                Vector3 transformedNormal = Vector3(v.nx, v.ny, v.nz).transformNormal(normalMatrix).normalized();
                v.nx = transformedNormal.getX(); v.ny = transformedNormal.getY(); v.nz = transformedNormal.getZ();

                // Tangent w (handedness) and the UVs are unchanged.
                Vector3 transformedTangent = Vector3(v.tx, v.ty, v.tz).transformNormal(normalMatrix).normalized();
                v.tx = transformedTangent.getX(); v.ty = transformedTangent.getY(); v.tz = transformedTangent.getZ();

                mergedVertices.push_back(v);
            }

            // World space: a mirrored source's triangles wind the other way.
            appendSourceIndices(mergedIndices, mi, ib.get(), vertCount, vertexOffset);

            BoundingBox instanceAabb = mi->aabb();
            if (!aabbInitialized) {
                mergedAabb = instanceAabb;
                aabbInitialized = true;
            } else {
                mergedAabb.add(instanceAabb);
            }

            vertexOffset += static_cast<uint32_t>(vertCount);
        }

        // --- 4. Create GPU buffers. ---
        const int mergedVertCount = static_cast<int>(mergedVertices.size());
        const int mergedIdxCount = static_cast<int>(mergedIndices.size());

        auto vertFormat = meshInstances[0]->mesh()->getVertexBuffer()->format();
        VertexBufferOptions vbOpts;
        vbOpts.data.resize(mergedVertCount * sizeof(PackedVertex));
        std::memcpy(vbOpts.data.data(), mergedVertices.data(), vbOpts.data.size());

        auto mergedVB = _device->createVertexBuffer(vertFormat, mergedVertCount, vbOpts);
        if (!mergedVB) {
            spdlog::warn("[BatchManager] Failed to create merged vertex buffer ({} verts)", mergedVertCount);
            return nullptr;
        }
        mergedVB->unlock();

        // UINT32: merged geometry may exceed 65535 vertices.
        std::vector<uint8_t> idxData(mergedIdxCount * sizeof(uint32_t));
        std::memcpy(idxData.data(), mergedIndices.data(), idxData.size());

        auto mergedIB = _device->createIndexBuffer(INDEXFORMAT_UINT32, mergedIdxCount, idxData);
        if (!mergedIB) {
            spdlog::warn("[BatchManager] Failed to create merged index buffer ({} indices)", mergedIdxCount);
            return nullptr;
        }

        // --- 5. Create Mesh. ---
        auto mergedMesh = std::make_shared<Mesh>();
        mergedMesh->setVertexBuffer(mergedVB);
        mergedMesh->setIndexBuffer(mergedIB);
        mergedMesh->setAabb(mergedAabb);

        Primitive prim;
        prim.type = PRIMITIVE_TRIANGLES;
        prim.base = 0;
        prim.count = mergedIdxCount;
        prim.indexed = true;
        mergedMesh->setPrimitive(prim);

        // --- 6. Create MeshInstance. ---
        auto batch = std::make_unique<Batch>();
        batch->batchGroupId = batchGroupId;
        batch->mesh = mergedMesh;
        batch->vertexBuffer = mergedVB;
        batch->indexBuffer = mergedIB;

        // Identity transform: geometry is already in world space.
        batch->node.setPosition(Vector3(0, 0, 0));
        // A parentless root: without this the shadow caster filter (node()->enabled()) drops it.
        batch->node.setEnabledInHierarchy(true);

        Material* sharedMaterial = meshInstances[0]->material();
        batch->meshInstance = std::make_unique<MeshInstance>(
            mergedMesh.get(), sharedMaterial, &batch->node);

        copyBatchDrawState(*batch->meshInstance, *meshInstances[0]);

        for (auto* mi : meshInstances) {
            mi->setVisible(false);
            batch->origMeshInstances.push_back(mi);
        }

        return batch;
    }
    // -------------------------------------------------------------------------
    // updateAll()
    // -------------------------------------------------------------------------
    void BatchManager::updateAll()
    {
        // Rebuild dirty groups before the refresh below; needs the scene prepare() recorded.
        if (!_dirtyGroups.empty() && _scene) {
            const std::vector<int> dirty = _dirtyGroups;
            generate(_scene, dirty);
        }

        for (auto& batch : _batches) {
            if (!batch->dynamic) continue;
            if (batch->skinBatchInstance) {
                batch->skinBatchInstance->updateMatrices();
            }
            batch->updateBoundingBox();
        }
    }

    // -------------------------------------------------------------------------
    // createDynamicBatch(): palette at Metal buffer slot 6.
    // -------------------------------------------------------------------------
    std::unique_ptr<Batch> BatchManager::createDynamicBatch(
        const std::vector<MeshInstance*>& meshInstances, int batchGroupId)
    {
        if (meshInstances.empty() || !_device) return nullptr;
        if (!listIsMergeable(meshInstances)) return nullptr;

        // --- 1. Count total vertices and indices. ---
        int totalVertices = 0;
        int totalIndices = 0;
        for (auto* mi : meshInstances) {
            auto vb = mi->mesh()->getVertexBuffer();
            auto ib = mi->mesh()->getIndexBuffer();
            if (!vb) continue;

            totalVertices += vb->numVertices();
            if (ib) {
                totalIndices += ib->numIndices();
            } else {
                totalIndices += vb->numVertices();
            }
        }

        if (totalVertices == 0) return nullptr;

        // --- 2. Allocate merged buffers (DynamicBatchVertex = 60 bytes). ---
        std::vector<DynamicBatchVertex> mergedVertices;
        mergedVertices.reserve(totalVertices);

        std::vector<uint32_t> mergedIndices;
        mergedIndices.reserve(totalIndices);

        std::vector<GraphNode*> boneNodes;
        boneNodes.reserve(meshInstances.size());

        uint32_t vertexOffset = 0;

        // --- 3. Merge geometry (local space — no world transform). ---
        for (int instIdx = 0; instIdx < static_cast<int>(meshInstances.size()); ++instIdx) {
            auto* mi = meshInstances[instIdx];
            auto vb = mi->mesh()->getVertexBuffer();
            auto ib = mi->mesh()->getIndexBuffer();
            if (!vb || vb->storage().empty()) continue;

            const int vertCount = vb->numVertices();
            const auto* srcVerts = reinterpret_cast<const PackedVertex*>(vb->storage().data());

            // Local space, plus the bone index: the instance's slot in boneNodes, not in meshInstances
            // (a skipped instance has no bone).
            const auto boneIndex = static_cast<float>(boneNodes.size());
            for (int i = 0; i < vertCount; i++) {
                const PackedVertex& sv = srcVerts[i];
                DynamicBatchVertex dv;
                std::memcpy(&dv, &sv, sizeof(PackedVertex));
                dv.boneIndex = boneIndex;
                mergedVertices.push_back(dv);
            }

            // The batch node is the identity, so a mirrored source's winding is reversed here.
            appendSourceIndices(mergedIndices, mi, ib.get(), vertCount, vertexOffset);

            boneNodes.push_back(mi->node());

            vertexOffset += static_cast<uint32_t>(vertCount);
        }

        // --- 4. Create GPU buffers (DynamicBatchVertex = 60 bytes). ---
        const int mergedVertCount = static_cast<int>(mergedVertices.size());
        const int mergedIdxCount = static_cast<int>(mergedIndices.size());

        auto dynamicElements = VertexFormat::standardElements();
        dynamicElements.push_back(
            {VertexSemantic::SEMANTIC_ATTR5, VertexDataType::TYPE_FLOAT32, 1, 56});
        auto dynamicFormat = std::make_shared<VertexFormat>(
            static_cast<int>(sizeof(DynamicBatchVertex)), std::move(dynamicElements));

        VertexBufferOptions vbOpts;
        vbOpts.data.resize(mergedVertCount * sizeof(DynamicBatchVertex));
        std::memcpy(vbOpts.data.data(), mergedVertices.data(), vbOpts.data.size());

        auto mergedVB = _device->createVertexBuffer(dynamicFormat, mergedVertCount, vbOpts);
        if (!mergedVB) {
            spdlog::warn("[BatchManager] Failed to create dynamic batch vertex buffer ({} verts)", mergedVertCount);
            return nullptr;
        }
        mergedVB->unlock();

        std::vector<uint8_t> idxData(mergedIdxCount * sizeof(uint32_t));
        std::memcpy(idxData.data(), mergedIndices.data(), idxData.size());

        auto mergedIB = _device->createIndexBuffer(INDEXFORMAT_UINT32, mergedIdxCount, idxData);
        if (!mergedIB) {
            spdlog::warn("[BatchManager] Failed to create dynamic batch index buffer ({} indices)", mergedIdxCount);
            return nullptr;
        }

        // --- 5. Create Mesh. ---
        auto mergedMesh = std::make_shared<Mesh>();
        mergedMesh->setVertexBuffer(mergedVB);
        mergedMesh->setIndexBuffer(mergedIB);

        Primitive prim;
        prim.type = PRIMITIVE_TRIANGLES;
        prim.base = 0;
        prim.count = mergedIdxCount;
        prim.indexed = true;
        mergedMesh->setPrimitive(prim);

        // --- 6. Create Batch + MeshInstance + SkinBatchInstance. ---
        auto batch = std::make_unique<Batch>();
        batch->batchGroupId = batchGroupId;
        batch->dynamic = true;
        batch->mesh = mergedMesh;
        batch->vertexBuffer = mergedVB;
        batch->indexBuffer = mergedIB;

        // Identity transform: per-instance transforms come from the palette.
        batch->node.setPosition(Vector3(0, 0, 0));
        // Parentless root, as in createBatch().
        batch->node.setEnabledInHierarchy(true);

        Material* sharedMaterial = meshInstances[0]->material();
        batch->meshInstance = std::make_unique<MeshInstance>(
            mergedMesh.get(), sharedMaterial, &batch->node);

        batch->meshInstance->setDynamicBatch(true);

        copyBatchDrawState(*batch->meshInstance, *meshInstances[0]);

        const size_t boneCount = boneNodes.size();
        batch->skinBatchInstance = std::make_unique<SkinBatchInstance>(std::move(boneNodes));
        batch->meshInstance->setSkinBatchInstance(batch->skinBatchInstance.get());

        batch->skinBatchInstance->updateMatrices();
        batch->updateBoundingBox();

        for (auto* mi : meshInstances) {
            mi->setVisible(false);
            batch->origMeshInstances.push_back(mi);
        }

        spdlog::trace("[BatchManager] Dynamic batch: {} instances, {} verts, {} indices, {} bones",
            meshInstances.size(), mergedVertCount, mergedIdxCount, boneCount);

        return batch;
    }

} // visutwin::canvas

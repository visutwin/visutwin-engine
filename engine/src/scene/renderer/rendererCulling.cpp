// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.11.2026
//
// Renderer: mesh-instance culling (the per camera and layer sets kept across frames) and
// GPU instance culling.
#include "rendererInternal.h"

#include "scene/multiMesh.h"

namespace visutwin::canvas
{
    using namespace renderer_internal;

    namespace
    {
        // Exact on purpose: both frusta come from the same code, so no tolerance (AGENTS.md).
        bool frustumsEqual(const Frustum& a, const Frustum& b)
        {
            for (int i = 0; i < 6; ++i) {
                if (a.planes[i] != b.planes[i]) {
                    return false;
                }
            }
            return true;
        }
    }

    void Renderer::setPrecompileFrame(const bool active, const bool frustumCulling)
    {
        if (_precompileFrame && !active) {
            _culledInstances.clear();
        }
        _precompileFrame = active;
        _precompileFrustumCulling = active && frustumCulling;
    }

    bool Renderer::cullSetCurrent(const CulledInstances& set, const Camera* camera, const Layer* layer,
        const Frustum& frustum) const
    {
        if (_precompileFrame || !_cullReuse || !set.valid || !layer ||
            set.cullVersion != CullVersion::forLayer(layer->id())) {
            return false;
        }
        const uint32_t cullingMask = camera ? camera->cullingMask() : 0xFFFFFFFFu;
        const bool skyVisible = camera ? camera->skyVisible() : true;
        return set.cullingMask == cullingMask && set.skyVisible == skyVisible && frustumsEqual(set.frustum, frustum);
    }

    void Renderer::checkReusedCullSet(Camera* camera, GraphNode* cameraNode, Layer* layer,
        const CulledInstances& reused)
    {
        CulledInstances fresh;
        CulledInstances* outs[1] = {&fresh};
        sweepMeshInstances(camera, cameraNode, &layer, outs, 1);
        if (fresh.opaque == reused.opaque && fresh.transparent == reused.transparent) {
            return;
        }
        ++_cullCheckMismatches;
        spdlog::error("[Renderer] VISUTWIN_CULL_CHECK: the reused cull set of camera {} layer {} differs from "
            "the sweep (opaque {} vs {}, transparent {} vs {}); something the sweep reads changed without "
            "moving the CullVersion", static_cast<const void*>(camera), layer ? layer->id() : -1,
            reused.opaque.size(), fresh.opaque.size(), reused.transparent.size(), fresh.transparent.size());
    }

    void Renderer::requestMeshInstanceCull(Camera* camera, Layer* layer)
    {
        if (!camera || !layer) {
            return;
        }
        auto& layers = _cullRequests[camera];
        if (layers.empty()) {
            _cullCameras.push_back(camera);
        }
        // De-duplicated: a camera asks for each layer once per sublayer.
        if (std::find(layers.begin(), layers.end(), layer) == layers.end()) {
            layers.push_back(layer);
        }
    }

    void Renderer::executeMeshInstanceCull()
    {
        _device->frameCounters().camerasRendered += static_cast<int>(_cullCameras.size());
        for (Camera* camera : _cullCameras) {
            // Before the frustum is built, so a listener may still move the camera.
            if (_scene) {
                _scene->fire("precull", camera);
            }
            // Every requested layer whose kept set is stale, in ONE sweep. Stamps are compared
            // after precull, so what a listener moves there re-culls.
            GraphNode* cameraNode = camera ? camera->node() : nullptr;
            const std::vector<Layer*>& layers = _cullRequests[camera];
            static thread_local std::vector<CulledInstances*> outs;
            static thread_local std::vector<Layer*> layersToCull;
            outs.clear();
            layersToCull.clear();
            {
                const ScopedMilliseconds cullTimer(_device->frameCounters().cullTime);
                const bool hasCameraFrustum = camera && cameraNode;
                const Frustum frustum = hasCameraFrustum ? buildCameraFrustum(camera, cameraNode) : Frustum{};
                for (Layer* layer : layers) {
                    CulledInstances& set = _culledInstances[{camera, layer}];
                    if (cullSetCurrent(set, camera, layer, frustum)) {
                        set.used = true;
                        ++_device->frameCounters().cullSetsReused;
                        if (_cullCheck) {
                            checkReusedCullSet(camera, cameraNode, layer, set);
                        }
                        continue;
                    }
                    layersToCull.push_back(layer);
                    outs.push_back(&set);
                }
            }
            if (!layersToCull.empty()) {
                cullMeshInstances(camera, cameraNode, layersToCull.data(), outs.data(), layersToCull.size());
            }
            if (_scene) {
                _scene->fire("postcull", camera);
            }
        }
        _cullCameras.clear();
        _cullRequests.clear();
    }

    const Renderer::CulledInstances& Renderer::culledInstances(Camera* camera,
        GraphNode* cameraNode, Layer* layer)
    {
        return resolveCulledInstances(camera, cameraNode, layer);
    }

    Renderer::CulledInstances& Renderer::resolveCulledInstances(Camera* camera, GraphNode* cameraNode, Layer* layer)
    {
        const auto key = std::make_pair(camera, layer);
        CulledInstances& entry = _culledInstances[key];

        // Re-cull when the camera's frustum differs from the set's (on the first frame the
        // aspect can change between the batch and the pass). The CullVersion is not compared.
        const bool hasCameraFrustum = camera && cameraNode;
        const Frustum current = hasCameraFrustum
            ? buildCameraFrustum(camera, cameraNode) : Frustum{};
        if (entry.used && frustumsEqual(entry.frustum, current)) {
            return entry;
        }

        // A pair the graph never asked for (an app-appended pass) or a changed camera; a kept
        // set still stands if nothing it reads changed.
        if (cullSetCurrent(entry, camera, layer, current)) {
            entry.used = true;
            ++_device->frameCounters().cullSetsReused;
            return entry;
        }
        cullMeshInstancesInto(camera, cameraNode, layer, entry);
        return entry;
    }

    void Renderer::cullMeshInstancesInto(Camera* camera, GraphNode* cameraNode, Layer* layer,
        CulledInstances& out)
    {
        CulledInstances* outs[1] = {&out};
        cullMeshInstances(camera, cameraNode, &layer, outs, 1);
    }

    void Renderer::cullMeshInstances(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
        CulledInstances* const* outs, const size_t layerCount)
    {
        // A precompile frame culls by other rules and is rare: the sweep serves it.
        if (!_cullListsEnabled || _precompileFrame) {
            sweepMeshInstances(camera, cameraNode, layers, outs, layerCount);
            return;
        }
        cullFromLists(camera, cameraNode, layers, outs, layerCount);
        if (_cullCheck) {
            checkCulledAgainstSweep(camera, cameraNode, layers, outs, layerCount);
        }
    }

    void Renderer::checkCulledAgainstSweep(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
        CulledInstances* const* outs, const size_t layerCount)
    {
        for (size_t i = 0; i < layerCount; ++i) {
            if (!layers[i]) {
                continue;
            }
            CulledInstances fresh;
            CulledInstances* freshOuts[1] = {&fresh};
            sweepMeshInstances(camera, cameraNode, &layers[i], freshOuts, 1);
            if (fresh.opaque == outs[i]->opaque && fresh.transparent == outs[i]->transparent) {
                continue;
            }
            ++_cullCheckMismatches;
            spdlog::error("[Renderer] VISUTWIN_CULL_CHECK: the set culled from the cull list of camera {} layer {} "
                "differs from the sweep (opaque {} vs {}, transparent {} vs {}); the list holds something that "
                "changed without moving the CullVersion", static_cast<const void*>(camera), layers[i]->id(),
                outs[i]->opaque.size(), fresh.opaque.size(), outs[i]->transparent.size(), fresh.transparent.size());
        }
    }

    void Renderer::buildCullLists(Layer* const* layers, CullList* const* lists, const size_t layerCount)
    {
        constexpr size_t kMaxLayersPerPass = 64;
        if (layerCount > kMaxLayersPerPass) {
            buildCullLists(layers, lists, kMaxLayersPerPass);
            buildCullLists(layers + kMaxLayersPerPass, lists + kMaxLayersPerPass, layerCount - kMaxLayersPerPass);
            return;
        }
        std::array<int, kMaxLayersPerPass> layerIds{};
        std::array<uint64_t, kMaxLayersPerPass> layerBits{};
        for (size_t i = 0; i < layerCount; ++i) {
            CullList& list = *lists[i];
            list.items.clear();
            layerIds[i] = layers[i]->id();
            layerBits[i] = CullVersion::layerBit(layerIds[i]);
            list.layerId = layerIds[i];
            // Read before the pass, which moves nothing.
            list.structure = CullVersion::structure();
            list.version = CullVersion::forLayer(layerIds[i]);
        }

        const auto fallbackMaterial = getDefaultMaterial(_device);
        // What the sweep's classify rejects whatever the camera is not listed.
        const auto describe = [&](MeshInstance* meshInstance, CullItem& item) {
            if (!meshInstance->visible() || !meshInstance->mesh() || !meshInstance->mesh()->hasVertexBuffer()) {
                return false;
            }
            const Material* material = meshInstance->material() ? meshInstance->material() : fallbackMaterial.get();
            if (!material) {
                return false;
            }
            const bool skybox = material->isSkybox();
            item.instance = meshInstance;
            item.node = meshInstance->node();
            item.mask = meshInstance->mask();
            item.flags = static_cast<uint8_t>(
                (skybox ? CullItem::Skybox : 0) |
                (!skybox && meshInstance->cull() ? CullItem::FrustumCulled : 0) |
                (material->transparent() ? CullItem::Transparent : 0) |
                (meshInstance->replacesSky() ? CullItem::ReplacesSky : 0) |
                (meshInstance->onlyCamera() ? CullItem::OnlyCamera : 0) |
                (!skybox && meshInstance->visibilityRange().limits() ? CullItem::VisibilityRange : 0));
            const MeshInstance::BoundsSource source = meshInstance->boundsSource();
            item.boundsSource = static_cast<uint8_t>(source);
            // Uncached bounds are asked for at each cull.
            if ((item.flags & CullItem::FrustumCulled) && source != MeshInstance::BoundsSource::Uncached) {
                item.bounds = meshInstance->aabb();
                item.nodeAabbVer = item.node ? item.node->aabbVer() : 0;
            }
            return true;
        };

        // Each list in its bucket's order: components in creation order, then the layer's own.
        for (auto* renderComponent : instancesOf<RenderComponent>(componentRegistry())) {
            if (!renderComponent || !renderComponent->active()) {
                continue;
            }
            uint64_t onLayers = 0;
            for (const int layerId : renderComponent->layers()) {
                for (size_t i = 0; i < layerCount; ++i) {
                    if (layerIds[i] == layerId) {
                        onLayers |= uint64_t{1} << i;
                    }
                }
            }
            if (onLayers == 0) {
                continue;
            }
            uint64_t stamped = 0;
            for (uint64_t remaining = onLayers; remaining != 0; remaining &= remaining - 1) {
                stamped |= layerBits[static_cast<size_t>(std::countr_zero(remaining))];
            }
            for (auto* meshInstance : renderComponent->meshInstances()) {
                if (!meshInstance) {
                    continue;
                }
                // Also one not listed: it must stamp these layers when it moves or changes.
                meshInstance->addCullLayers(stamped);
                CullItem item;
                if (!describe(meshInstance, item)) {
                    continue;
                }
                for (uint64_t remaining = onLayers; remaining != 0; remaining &= remaining - 1) {
                    lists[static_cast<size_t>(std::countr_zero(remaining))]->items.push_back(item);
                }
            }
        }
        for (size_t i = 0; i < layerCount; ++i) {
            for (auto* meshInstance : layers[i]->meshInstances()) {
                if (!meshInstance) {
                    continue;
                }
                meshInstance->addCullLayers(layerBits[i]);
                if (CullItem item; describe(meshInstance, item)) {
                    lists[i]->items.push_back(item);
                }
            }
        }
    }

    void Renderer::refreshCullListBounds(CullList& list)
    {
        for (CullItem& item : list.items) {
            if (!(item.flags & CullItem::FrustumCulled)) {
                continue;
            }
            switch (static_cast<MeshInstance::BoundsSource>(item.boundsSource)) {
            case MeshInstance::BoundsSource::Node:
                if (item.node->aabbVer() != item.nodeAabbVer) {
                    item.bounds = item.instance->aabb();
                    item.nodeAabbVer = item.node->aabbVer();
                }
                break;
            case MeshInstance::BoundsSource::Bones:
                item.bounds = item.instance->aabb();
                break;
            case MeshInstance::BoundsSource::Fixed:
            case MeshInstance::BoundsSource::Uncached:
                break;
            }
        }
    }

    void Renderer::cullFromLists(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
        CulledInstances* const* outs, const size_t layerCount)
    {
        // Layers whose list is not worth rebuilding this frame.
        static thread_local std::vector<Layer*> sweptLayers;
        static thread_local std::vector<CulledInstances*> sweptOuts;
        sweptLayers.clear();
        sweptOuts.clear();
        cullFromListsTimed(camera, cameraNode, layers, outs, layerCount, sweptLayers, sweptOuts);
        if (!sweptLayers.empty()) {
            sweepMeshInstances(camera, cameraNode, sweptLayers.data(), sweptOuts.data(), sweptLayers.size());
        }
    }

    void Renderer::cullFromListsTimed(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
        CulledInstances* const* outs, const size_t layerCount, std::vector<Layer*>& sweptLayers,
        std::vector<CulledInstances*>& sweptOuts)
    {
        const ScopedMilliseconds cullTimer(_device->frameCounters().cullTime);

        const bool hasCameraFrustum = camera && cameraNode;
        const Frustum cameraFrustum = hasCameraFrustum ? buildCameraFrustum(camera, cameraNode) : Frustum{};
        const Vector3 cameraPosition = hasCameraFrustum ? cameraNode->position() : Vector3();
        const bool frustumTest = hasCameraFrustum;
        const uint32_t cullingMask = camera ? camera->cullingMask() : 0xFFFFFFFFu;
        const bool skyVisible = camera ? camera->skyVisible() : true;

        // The lists first: every stale one in one pass of the scene, or only its bounds.
        static thread_local std::vector<CullList*> lists;
        static thread_local std::vector<Layer*> staleLayers;
        static thread_local std::vector<CullList*> staleLists;
        lists.assign(layerCount, nullptr);
        staleLayers.clear();
        staleLists.clear();
        const uint64_t structure = CullVersion::structure();
        for (size_t i = 0; i < layerCount; ++i) {
            if (!layers[i]) {
                continue;
            }
            CullList& list = _cullLists[layers[i]];
            list.used = true;
            if (list.changedFrame != _cullFrame) {
                const bool changed = list.seenStructure != structure;
                list.churning = changed && list.changedFrame + 1 == _cullFrame;
                if (changed) {
                    list.changedFrame = _cullFrame;
                }
            }
            list.seenStructure = structure;
            if (list.structure == structure && list.layerId == layers[i]->id()) {
                lists[i] = &list;
            } else if (list.churning) {
                sweptLayers.push_back(layers[i]);
                sweptOuts.push_back(outs[i]);
            } else {
                lists[i] = &list;
                // A layer may be requested twice in one call: built once.
                if (std::find(staleLayers.begin(), staleLayers.end(), layers[i]) == staleLayers.end()) {
                    staleLayers.push_back(layers[i]);
                    staleLists.push_back(&list);
                }
            }
        }
        if (!staleLayers.empty()) {
            buildCullLists(staleLayers.data(), staleLists.data(), staleLayers.size());
            _cullListBuilds += staleLayers.size();
        }

        for (size_t i = 0; i < layerCount; ++i) {
            if (layers[i] && !lists[i]) {
                continue;   // swept
            }
            CulledInstances& out = *outs[i];
            out.opaque.clear();
            out.transparent.clear();
            out.opaqueOrder.valid = false;
            out.transparentOrder.valid = false;
            if (!layers[i]) {
                continue;
            }
            CullList& list = *lists[i];
            const uint64_t version = CullVersion::forLayer(list.layerId);
            if (list.version != version) {
                refreshCullListBounds(list);
                list.version = version;
            }

            out.frustum = cameraFrustum;
            out.cullVersion = version;
            out.cullingMask = cullingMask;
            out.skyVisible = skyVisible;
            out.valid = true;
            out.used = true;

            for (const CullItem& item : list.items) {
                if ((item.mask & cullingMask) == 0u) {
                    continue;
                }
                if ((item.flags & CullItem::OnlyCamera) && item.instance->onlyCamera() != camera) {
                    continue;
                }
                if ((item.flags & CullItem::ReplacesSky) && (!camera || skyVisible)) {
                    continue;
                }
                if ((item.flags & CullItem::Skybox) && camera && !skyVisible) {
                    continue;
                }
                if (frustumTest && (item.flags & CullItem::FrustumCulled)) {
                    const bool uncached =
                        item.boundsSource == static_cast<uint8_t>(MeshInstance::BoundsSource::Uncached);
                    if (!isVisibleInFrustum(cameraFrustum, uncached ? item.instance->aabb() : item.bounds)) {
                        continue;
                    }
                }
                if (frustumTest && (item.flags & CullItem::VisibilityRange) &&
                    item.instance->visibilityFrom(cameraPosition).hidden()) {
                    continue;
                }
                ((item.flags & CullItem::Transparent) ? out.transparent : out.opaque).push_back(item.instance);
            }
        }
    }

    void Renderer::sweepMeshInstances(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
        CulledInstances* const* outs, const size_t layerCount)
    {
        // A bit per requested layer, so a sweep serves at most this many (more go in slices).
        constexpr size_t kMaxLayersPerSweep = 64;
        if (layerCount > kMaxLayersPerSweep) {
            sweepMeshInstances(camera, cameraNode, layers, outs, kMaxLayersPerSweep);
            sweepMeshInstances(camera, cameraNode, layers + kMaxLayersPerSweep, outs + kMaxLayersPerSweep,
                layerCount - kMaxLayersPerSweep);
            return;
        }

        const ScopedMilliseconds cullTimer(_device->frameCounters().cullTime);

        const bool hasCameraFrustum = camera && cameraNode;
        const Frustum cameraFrustum = hasCameraFrustum
            ? buildCameraFrustum(camera, cameraNode) : Frustum{};
        const Vector3 cameraPosition = hasCameraFrustum ? cameraNode->position() : Vector3();
        // A precompile culls nothing by view, unless asked to (setPrecompileFrame).
        const bool frustumTest = hasCameraFrustum && (!_precompileFrame || _precompileFrustumCulling);
        const uint32_t cullingMask = camera ? camera->cullingMask() : 0xFFFFFFFFu;

        // The stamps are read before the sweep (which moves nothing).
        const bool skyVisible = camera ? camera->skyVisible() : true;

        std::array<int, kMaxLayersPerSweep> layerIds{};
        std::array<uint64_t, kMaxLayersPerSweep> layerBits{};
        uint64_t requested = 0;
        for (size_t i = 0; i < layerCount; ++i) {
            CulledInstances& out = *outs[i];
            out.opaque.clear();
            out.transparent.clear();
            out.opaqueOrder.valid = false;
            out.transparentOrder.valid = false;
            if (!layers[i]) {
                continue;
            }
            out.frustum = cameraFrustum;
            out.cullVersion = CullVersion::forLayer(layers[i]->id());
            out.cullingMask = cullingMask;
            out.skyVisible = skyVisible;
            out.valid = true;
            out.used = true;
            layerIds[i] = layers[i]->id();
            layerBits[i] = CullVersion::layerBit(layerIds[i]);
            requested |= uint64_t{1} << i;
        }
        if (requested == 0) {
            return;
        }

        const auto fallbackMaterial = getDefaultMaterial(_device);

        enum class Bucket { None, Opaque, Transparent };
        // Whether the camera draws this instance and in which sublayer, decided ONCE for all
        // the requested layers holding it.
        const auto classify = [&](MeshInstance* meshInstance) {
            if (!meshInstance || !meshInstance->visible() || !meshInstance->mesh()) {
                return Bucket::None;
            }
            if (!meshInstance->mesh()->hasVertexBuffer()) {
                return Bucket::None;
            }
            if ((meshInstance->mask() & cullingMask) == 0u) {
                return Bucket::None;
            }
            if (meshInstance->onlyCamera() && meshInstance->onlyCamera() != camera) {
                return Bucket::None;
            }
            if (meshInstance->replacesSky() && (!camera || camera->skyVisible())) {
                return Bucket::None;
            }

            const Material* material = meshInstance->material()
                ? meshInstance->material() : fallbackMaterial.get();
            if (!material) {
                return Bucket::None;
            }

            // A camera may leave the scene's sky to an effect of its frame.
            if (material->isSkybox() && camera && !camera->skyVisible()) {
                return Bucket::None;
            }

            // A skybox has no meaningful bounds and is never frustum culled.
            if (!material->isSkybox() && frustumTest && meshInstance->cull() &&
                !isVisibleInFrustum(cameraFrustum, meshInstance->aabb())) {
                return Bucket::None;
            }
            // Outside its visibility range; a reused set keeps the answer (the camera has not moved).
            if (frustumTest && !material->isSkybox() && meshInstance->visibilityFrom(cameraPosition).hidden()) {
                return Bucket::None;
            }

            return material->transparent() ? Bucket::Transparent : Bucket::Opaque;
        };
        const auto push = [&](const size_t i, const Bucket bucket, MeshInstance* meshInstance) {
            (bucket == Bucket::Transparent ? outs[i]->transparent : outs[i]->opaque).push_back(meshInstance);
        };

        // ONE sweep of the components for all the camera's layers. Bucket order: components in
        // creation order, then the layer's own instances.
        for (auto* renderComponent : instancesOf<RenderComponent>(componentRegistry())) {
            if (!renderComponent || !renderComponent->active()) {
                continue;
            }
            uint64_t onLayers = 0;
            for (const int layerId : renderComponent->layers()) {
                for (size_t i = 0; i < layerCount; ++i) {
                    if (layerIds[i] == layerId) {
                        onLayers |= uint64_t{1} << i;
                    }
                }
            }
            onLayers &= requested;
            if (onLayers == 0) {
                continue;
            }
            uint64_t stamped = 0;
            for (uint64_t remaining = onLayers; remaining != 0; remaining &= remaining - 1) {
                stamped |= layerBits[static_cast<size_t>(std::countr_zero(remaining))];
            }
            for (auto* meshInstance : renderComponent->meshInstances()) {
                // Before the tests: one culled now must still stamp these layers when it moves.
                if (meshInstance) {
                    meshInstance->addCullLayers(stamped);
                }
                const Bucket bucket = classify(meshInstance);
                if (bucket == Bucket::None) {
                    continue;
                }
                for (uint64_t remaining = onLayers; remaining != 0; remaining &= remaining - 1) {
                    push(static_cast<size_t>(std::countr_zero(remaining)), bucket, meshInstance);
                }
            }
        }

        // Instances added to a layer directly rather than through a component.
        for (size_t i = 0; i < layerCount; ++i) {
            if (!layers[i]) {
                continue;
            }
            for (auto* meshInstance : layers[i]->meshInstances()) {
                if (meshInstance) {
                    meshInstance->addCullLayers(layerBits[i]);
                }
                if (const Bucket bucket = classify(meshInstance); bucket != Bucket::None) {
                    push(i, bucket, meshInstance);
                }
            }
        }
    }

    void Renderer::dispatchGpuInstanceCulling(const std::vector<Camera*>& cameras)
    {
        if (!_device || MeshInstance::gpuCulledInstanceCount() == 0) {
            return;
        }
        // Each camera's frustum planes, once. Occlusion, for a camera whose frame does not cull
        // in the frame, uses its previous frame's pyramid and the matrix it was rendered with.
        const int version = _device->renderVersion();
        std::vector<GpuCullView> views;
        views.reserve(cameras.size());
        for (Camera* camera : cameras) {
            // A multi-view camera gets no output: its draws take the whole instance buffer.
            if (!camera || !camera->node() || camera->multiView()) {
                continue;
            }
            GpuCullView view;
            view.camera = camera;
            const Matrix4 vp = camera->projectionMatrix() * camera->node()->worldTransform().inverse();
            InstanceCuller::extractFrustumPlanes(reinterpret_cast<const float*>(&vp), view.planes);
            const auto& handle = camera->hiZMapHandle();
            if (!camera->gpuOcclusionInFrame() && handle && handle->renderVersion == version - 1 &&
                !handle->texture.expired()) {
                view.hiZ = handle;
                view.occlusionViewProjection = handle->viewProjection;
                // The late pass re-tests what this drops against the pyramid of this frame.
                view.recordRejected = camera->gpuOcclusionSecondPhase() && camera->renderPassHiZ();
            }
            views.push_back(std::move(view));
        }
        cullGpuInstances(views);
    }

    void Renderer::dispatchGpuShadowCulling()
    {
        if (!_device || !_gpuShadowCulling || MeshInstance::gpuCulledInstanceCount() == 0) {
            return;
        }
        const int version = _device->renderVersion();
        for (auto* component : instancesOf<LightComponent>(componentRegistry())) {
            Light* light = component && component->active() ? component->light() : nullptr;
            if (!light || !light->castShadows()) {
                continue;
            }
            for (const auto& rd : light->renderDataList()) {
                Camera* shadowCamera = rd ? rd->shadowCamera.get() : nullptr;
                if (!shadowCamera || !shadowCamera->node() || rd->visibleCastersFrame != version) {
                    continue;
                }
                GpuCullView view;
                bool any = false;
                for (MeshInstance* mi : rd->visibleCasters) {
                    if (!mi || !mi->gpuCullingEnabled()) {
                        continue;
                    }
                    if (!any) {
                        any = true;
                        view.camera = shadowCamera;
                        const Matrix4 vp = shadowCamera->projectionMatrix() *
                            shadowCamera->node()->worldTransform().inverse();
                        InstanceCuller::extractFrustumPlanes(reinterpret_cast<const float*>(&vp), view.planes);
                    }
                    cullGpuMeshInstance(*mi, {view}, version);
                }
            }
        }
    }

    void Renderer::dispatchGSplatSorts(const std::vector<RenderAction*>& actions)
    {
        if (!_device || GSplatInstance::gpuSortInstanceCount() == 0) {
            return;
        }
        for (auto* component : instancesOf<RenderComponent>(componentRegistry())) {
            if (!component || !component->active()) {
                continue;
            }
            for (MeshInstance* meshInstance : component->meshInstances()) {
                GSplatInstance* gsplat = meshInstance ? meshInstance->gsplatInstance() : nullptr;
                GSplatGpuSorter* sorter = gsplat ? gsplat->gpuSorter() : nullptr;
                if (!sorter || !meshInstance->visible() || !meshInstance->node()) {
                    continue;
                }
                const Matrix4 model = meshInstance->node()->worldTransform();
                const auto& layers = component->layers();
                for (const RenderAction* action : actions) {
                    Camera* camera = action && action->camera ? action->camera->camera() : nullptr;
                    // A multi-view camera keeps the sorting thread's order.
                    if (!camera || !camera->node() || camera->multiView() || !action->layer ||
                        std::find(layers.begin(), layers.end(), action->layer->id()) == layers.end()) {
                        continue;
                    }
                    const Matrix4& cameraWorld = camera->node()->worldTransform();
                    const Vector3 forward = Vector3(cameraWorld.getColumn(2)).normalized() * -1.0f;
                    const Matrix4 clipFromLocal = camera->projectionMatrix() * cameraWorld.inverse() * model;
                    sorter->sort(camera, gsplat->resource()->splatBuffer(), clipFromLocal,
                        GSplatInstance::sortDirection(model, forward), gsplat->resource()->data().aabb(),
                        meshInstance->getIndirectMetaData());
                }
            }
        }
    }

    void Renderer::cullGpuInstancesInFrame(Camera* camera, const Matrix4& depthViewProjection)
    {
        if (!_device || !camera || !camera->node() || MeshInstance::gpuCulledInstanceCount() == 0) {
            return;
        }
        const auto& handle = camera->hiZMapHandle();
        if (!handle || handle->renderVersion != _device->renderVersion() || handle->texture.expired()) {
            return;
        }
        GpuCullView view;
        view.camera = camera;
        const Matrix4 vp = camera->projectionMatrix() * camera->node()->worldTransform().inverse();
        InstanceCuller::extractFrustumPlanes(reinterpret_cast<const float*>(&vp), view.planes);
        view.hiZ = handle;
        view.occlusionViewProjection = depthViewProjection;
        cullGpuInstances({view});
    }

    void Renderer::cullGpuInstancesLate(Camera* camera)
    {
        if (!_device || !camera || !camera->node() || MeshInstance::gpuCulledInstanceCount() == 0 ||
            camera->occlusionRejectedVersion() != _device->renderVersion()) {
            return;
        }
        const auto& handle = camera->hiZMapHandle();
        if (!handle || handle->renderVersion != _device->renderVersion() || handle->texture.expired()) {
            return;
        }
        GpuCullView view;
        view.camera = camera;
        view.hiZ = handle;
        view.occlusionViewProjection = handle->viewProjection;
        view.late = true;
        cullGpuInstances({view});
    }

    void Renderer::cullMultiMesh(MeshInstance& mi, const MultiMesh& multiMesh, const std::vector<GpuCullView>& views,
        const float* nodeMatrix, const bool identity, const float maxScale, const int version)
    {
        // Indirect commands past instance 0 need the device's say.
        if (!_device->supportsIndirectFirstInstance() || !multiMesh.drawIdBuffer() || !multiMesh.memberBuffer()) {
            return;
        }
        MultiCullParams params{};
        params.counts[0] = static_cast<uint32_t>(multiMesh.instanceCount());
        params.counts[1] = static_cast<uint32_t>(multiMesh.memberCount());
        params.occlusion[1] = maxScale;
        for (const GpuCullView& view : views) {
            auto* output = mi.gpuCullOutputFor(view.camera);
            if (!output || (view.late && (!mi.gpuOcclusionCulling() || output->rejectedVersion != version ||
                    output->culledVersion != version))) {
                continue;
            }
            std::shared_ptr<HiZMapHandle> hiZ;
            params.occlusion[0] = 0.0f;
            if (mi.gpuOcclusionCulling() && view.hiZ) {
                hiZ = view.hiZ;
                const Matrix4 toClip = view.occlusionViewProjection *
                    (mi.node() ? mi.node()->worldTransform() : Matrix4::identity());
                toClip.store(params.occlusionMatrix);
                params.occlusion[0] = 1.0f;
            }
            if (identity) {
                std::memcpy(params.frustumPlanes, view.planes, sizeof(view.planes));
            } else {
                for (int p = 0; p < 6; ++p) {
                    for (int c = 0; c < 4; ++c) {
                        params.frustumPlanes[p][c] = nodeMatrix[4 * c] * view.planes[p][0] +
                            nodeMatrix[4 * c + 1] * view.planes[p][1] + nodeMatrix[4 * c + 2] * view.planes[p][2] +
                            nodeMatrix[4 * c + 3] * view.planes[p][3];
                    }
                }
            }
            if (view.late) {
                output->culler->cullMultiLate(multiMesh.instanceBuffer(), multiMesh.drawIdBuffer(),
                    multiMesh.memberBuffer(), params, hiZ);
                if (mi.wrapLateCompacted(*output)) {
                    output->lateVersion = version;
                }
                continue;
            }
            const bool recordRejected = view.recordRejected && hiZ;
            output->culler->cullMulti(multiMesh.instanceBuffer(), multiMesh.drawIdBuffer(),
                multiMesh.memberBuffer(), params, hiZ, recordRejected);
            output->culledVersion = version;
            if (recordRejected) {
                output->rejectedVersion = version;
                view.camera->setOcclusionRejectedVersion(version);
            }
        }
    }

    void Renderer::cullGpuInstances(const std::vector<GpuCullView>& views)
    {
        if (views.empty()) {
            return;
        }
        const int version = _device->renderVersion();
        for (auto* rc : instancesOf<RenderComponent>(componentRegistry())) {
            // active(): a disabled entity's instances are not drawn.
            if (!rc || !rc->active()) {
                continue;
            }
            for (auto* mi : rc->meshInstances()) {
                if (mi && mi->gpuCullingEnabled()) {
                    cullGpuMeshInstance(*mi, views, version);
                }
            }
        }
    }

    void Renderer::cullGpuMeshInstance(MeshInstance& mi, const std::vector<GpuCullView>& views, const int version)
    {
        // An output not culled for this long belongs to a camera gone or no longer drawing.
        constexpr int kStaleFrames = 120;
        const auto& srcData = mi.instancingData();
        if (!srcData.vertexBuffer || srcData.count <= 0) {
            return;
        }
        // The kernel compacts 80-byte records; a buffer of another format set later is
        // drawn whole instead.
        if (!srcData.vertexBuffer->format() || !srcData.vertexBuffer->format()->hasInstanceColor()) {
            return;
        }
        auto* srcMesh = mi.mesh();
        if (!srcMesh) {
            return;
        }

        // The instances are in the NODE's space: world planes become M^T (n, d), which
        // keep world distances, and the sphere radius is scaled by M's largest axis.
        float m[16];
        (mi.node() ? mi.node()->worldTransform() : Matrix4::identity()).store(m);   // column-major
        static constexpr float kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        const bool identity = std::equal(std::begin(m), std::end(m), std::begin(kIdentity));
        const float maxScale = identity ? 1.0f : std::sqrt(std::max({
            m[0] * m[0] + m[1] * m[1] + m[2] * m[2],
            m[4] * m[4] + m[5] * m[5] + m[6] * m[6],
            m[8] * m[8] + m[9] * m[9] + m[10] * m[10]}));

        if (const auto& multiMesh = mi.multiMesh()) {
            cullMultiMesh(mi, *multiMesh, views, m, identity, maxScale, version);
            mi.pruneGpuCullOutputs(version - kStaleFrames);
            return;
        }

        InstanceCullParams params{};
        params.boundingSphereRadius = mi.instanceCullRadius() * maxScale;
        params.instanceCount = static_cast<uint32_t>(srcData.count);
        const auto prim = srcMesh->getPrimitive();
        params.indexCount  = static_cast<uint32_t>(prim.count);
        params.indexStart  = static_cast<uint32_t>(prim.base);
        params.baseVertex  = static_cast<int32_t>(prim.baseVertex);
        params.baseInstance = 0u;

        for (const GpuCullView& view : views) {
            auto* output = mi.gpuCullOutputFor(view.camera);
            if (!output || (view.late && (!mi.gpuOcclusionCulling() ||
                    output->rejectedVersion != version || output->culledVersion != version))) {
                continue;
            }
            // Occlusion against the view's pyramid, its view-projection carried into the
            // instances' space; a view without one culls by the frustum alone.
            std::shared_ptr<HiZMapHandle> hiZ;
            params.occlusion[0] = 0.0f;
            if (mi.gpuOcclusionCulling() && view.hiZ) {
                hiZ = view.hiZ;
                const Matrix4 toClip = view.occlusionViewProjection *
                    (mi.node() ? mi.node()->worldTransform() : Matrix4::identity());
                toClip.store(params.occlusionMatrix);
                params.occlusion[0] = 1.0f;
                params.occlusion[1] = mi.instanceCullRadius();
            }
            if (identity) {
                std::memcpy(params.frustumPlanes, view.planes, sizeof(view.planes));
            } else {
                for (int p = 0; p < 6; ++p) {
                    for (int c = 0; c < 4; ++c) {
                        params.frustumPlanes[p][c] = m[4 * c] * view.planes[p][0] +
                            m[4 * c + 1] * view.planes[p][1] + m[4 * c + 2] * view.planes[p][2] +
                            m[4 * c + 3] * view.planes[p][3];
                    }
                }
            }
            if (view.late) {
                output->culler->cullLate(srcData.vertexBuffer, params, hiZ);
                if (mi.wrapLateCompacted(*output)) {
                    output->lateVersion = version;
                }
                continue;
            }
            const bool recordRejected = view.recordRejected && hiZ;
            output->culler->cull(srcData.vertexBuffer, params, hiZ, recordRejected);
            output->culledVersion = version;
            if (recordRejected) {
                output->rejectedVersion = version;
                view.camera->setOcclusionRejectedVersion(version);
            }
        }
        mi.pruneGpuCullOutputs(version - kStaleFrames);
    }
}

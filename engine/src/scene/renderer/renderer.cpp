// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
// Renderer: construction, light visibility and the cluster grids. Culling, shadow-map culling
// and the forward layer are in renderer<Part>.cpp, sharing rendererInternal.h.
#include "rendererInternal.h"

namespace visutwin::canvas
{
    using namespace renderer_internal;

    namespace renderer_internal
    {
        /// A normalized rect (bottom-left origin) in pixels of a target (top-left origin).
        PixelRect normalizedRectToPixels(const Vector4& rect, const int targetWidth, const int targetHeight)
        {
            const auto clamp01 = [](const float v) { return std::clamp(v, 0.0f, 1.0f); };
            const float xNorm = clamp01(rect.getX());
            const float yNorm = clamp01(rect.getY());
            const float wNorm = clamp01(rect.getZ());
            const float hNorm = clamp01(rect.getW());
            const float topNorm = clamp01(yNorm + hNorm);

            PixelRect pixels;
            pixels.x = std::clamp(static_cast<int>(xNorm * static_cast<float>(targetWidth)),
                0, std::max(targetWidth - 1, 0));
            pixels.y = std::clamp(targetHeight - static_cast<int>(topNorm * static_cast<float>(targetHeight)),
                0, std::max(targetHeight - 1, 0));
            pixels.w = std::clamp(std::max(1, static_cast<int>(wNorm * static_cast<float>(targetWidth))),
                1, targetWidth - pixels.x);
            pixels.h = std::clamp(std::max(1, static_cast<int>(hNorm * static_cast<float>(targetHeight))),
                1, targetHeight - pixels.y);
            return pixels;
        }
    }

    // The material's base cull mode (a parameter lookup, worth caching per material). Shared
    // with the depth-only draw through cullModeResolve.h.
    CullMode resolveMaterialCullMode(const Material* material)
        {
            CullMode mode = material ? material->cullMode() : CullMode::CULLFACE_BACK;
            if (material) {
                int cullModeValue = static_cast<int>(mode);
                if (readParameterInt(findMaterialParameter(material, {"material_cullMode", "cullMode"}), cullModeValue)) {
                    if (cullModeValue >= static_cast<int>(CullMode::CULLFACE_NONE) &&
                        cullModeValue <= static_cast<int>(CullMode::CULLFACE_FRONTANDBACK)) {
                        mode = static_cast<CullMode>(cullModeValue);
                    }
                }
            }
            return mode;
        }

    // Node-scale flip: a per-draw sign check.
    CullMode applyNodeScaleFlip(const CullMode mode, GraphNode* node)
        {
            if ((mode == CullMode::CULLFACE_BACK || mode == CullMode::CULLFACE_FRONT) && node) {
                if (node->worldScaleSign() < 0.0f) {
                    return (mode == CullMode::CULLFACE_FRONT) ? CullMode::CULLFACE_BACK : CullMode::CULLFACE_FRONT;
                }
            }
            return mode;
        }

    CullMode resolveCullMode(const Material* material, GraphNode* node)
    {
        return applyNodeScaleFlip(resolveMaterialCullMode(material), node);
    }

    Renderer::Renderer(const std::shared_ptr<GraphicsDevice>& device, const std::shared_ptr<Scene>& scene) : _device(device), _scene(scene)
    {
        runLightingValidationSelfTest();

        _lightTextureAtlas = std::make_unique<LightTextureAtlas>(device);

        _shadowRenderer = std::make_unique<ShadowRenderer>();

        // VISUTWIN_CULL_CHECK=1: check every reused cull set and draw order against a fresh one.
        if (const char* value = std::getenv("VISUTWIN_CULL_CHECK"); value && *value && *value != '0') {
            _cullCheck = true;
        }
        // VISUTWIN_CULL_LISTS=0: cull by the sweep of the scene, the A/B control.
        if (const char* value = std::getenv("VISUTWIN_CULL_LISTS"); value && *value == '0') {
            _cullListsEnabled = false;
        }
        // VISUTWIN_CULL_REUSE=0: cull every set every frame, the A/B control.
        if (const char* value = std::getenv("VISUTWIN_CULL_REUSE"); value && *value == '0') {
            _cullReuse = false;
        }
        // VISUTWIN_GPU_SHADOW_CULL=0: shadow faces draw every instance, the A/B control.
        if (const char* value = std::getenv("VISUTWIN_GPU_SHADOW_CULL"); value && *value == '0') {
            _gpuShadowCulling = false;
        }

        _shadowRendererLocal = std::make_unique<ShadowRendererLocal>(_shadowRenderer.get());
        _shadowRendererDirectional = std::make_unique<ShadowRendererDirectional>(device, _shadowRenderer.get());

        // Always constructed, so clustered lighting can be turned on at any time.
        _renderPassUpdateClustered = std::make_unique<RenderPassUpdateClustered>(
            device, this, _shadowRenderer.get(), _shadowRendererLocal.get(), _lightTextureAtlas.get()
        );

    }

    ComponentRegistry* Renderer::componentRegistry() const
    {
        return _scene ? _scene->componentRegistry() : nullptr;
    }

    void Renderer::syncShadowComponentRegistry()
    {
        _shadowRenderer->setComponentRegistry(componentRegistry());
    }

    void Renderer::resetLightVisibility()
    {
        for (auto* lightComponent : instancesOf<LightComponent>(componentRegistry())) {
            if (lightComponent) {
                if (Light* sceneLight = lightComponent->light()) {
                    sceneLight->setVisibleThisFrame(false);
                    sceneLight->setMaxScreenSize(0.0f);
                    // An atlas slot is per frame: a culled light must not keep a rect another
                    // light may now own.
                    sceneLight->setAtlasViewportAllocated(false);
                    sceneLight->setAtlasSlotUpdated(false);
                }
            }
        }
    }

    void Renderer::cullLights(Camera* camera)
    {
        const ScopedMilliseconds cullTimer(_device->frameCounters().cullTime);
        GraphNode* cameraNode = camera ? camera->node() : nullptr;
        if (!camera || !cameraNode) {
            return;
        }
        const Frustum frustum = buildCameraFrustum(camera, cameraNode);
        const bool clusteredEnabled = _scene && _scene->clusteredLightingEnabled();

        for (auto* lightComponent : instancesOf<LightComponent>(componentRegistry())) {
            // active(), not enabled().
            if (!lightComponent || !lightComponent->active()) {
                continue;
            }
            Light* sceneLight = lightComponent->light();
            if (!sceneLight) {
                continue;
            }

            // A directional light has nothing to test.
            if (lightComponent->type() == LightType::LIGHTTYPE_DIRECTIONAL) {
                sceneLight->setVisibleThisFrame(true);
                continue;
            }

            // Tested even when an earlier camera reached it: its screen size is the maximum
            // over every camera, which ranks it for an atlas slot.
            const BoundingSphere bounds = sceneLight->boundingSphere();
            if (frustum.checkSphere(bounds.center(), bounds.radius())) {
                sceneLight->setVisibleThisFrame(true);
                sceneLight->setMaxScreenSize(std::max(sceneLight->maxScreenSize(), camera->screenSize(bounds)));
                continue;
            }
            if (sceneLight->visibleThisFrame()) {
                continue;   // another camera reached it; this one does not see it
            }

            // Outside clustered lighting a shadow caster that never had a map is marked visible
            // to get one allocated; one that has a map stays culled.
            if (!clusteredEnabled && sceneLight->castShadows() && !sceneLight->shadowMap()) {
                sceneLight->setVisibleThisFrame(true);
            }
        }
    }

    void Renderer::resetClusters()
    {
        _clustersByLightSet.clear();
        _clustersUsedThisFrame = 0;
    }

    WorldClusters* Renderer::clustersForLightSet(const uint64_t lightSetHash,
        const std::vector<ClusterLightData>& lights, const std::vector<ClusterDecalData>& decals)
    {
        // Layers seeing the same lights share a grid.
        if (const auto found = _clustersByLightSet.find(lightSetHash);
            found != _clustersByLightSet.end()) {
            return found->second;
        }

        // Pooled: the buffers are too large to allocate per frame.
        if (_clustersUsedThisFrame >= _clusterPool.size()) {
            _clusterPool.push_back(std::make_unique<WorldClusters>(_clusterConfig));
        }
        WorldClusters* clusters = _clusterPool[_clustersUsedThisFrame++].get();
        {
            FrameCounters& counters = _device->frameCounters();
            const ScopedMilliseconds clusterTimer(counters.lightClustersTime);
            clusters->update(lights, decals);
            counters.lightClusters = static_cast<int>(_clustersUsedThisFrame);
        }
        _clustersByLightSet[lightSetHash] = clusters;
        return clusters;
    }

    uint64_t Renderer::lightSetHash(std::vector<const void*> members)
    {
        // Order-independent hash: sort, then fold (XOR would collide on repeated pairs).
        std::sort(members.begin(), members.end());
        uint64_t hash = kFnv1aOffsetBasis;
        for (const void* member : members) {
            hash = fnv1aBytesOf(hash, reinterpret_cast<uintptr_t>(member));
        }
        return hash;
    }

    void Renderer::bindLayerClusters(const WorldClusters* clusters)
    {
        // EVERY layer binds its own grid: layers may be on different grids.
        if (clusters->lightCount() > 0) {
            _device->setClusterBuffers(
                clusters->lightData(), clusters->lightDataSize(),
                clusters->cellData(), clusters->cellDataSize());

            const auto& bMin = clusters->boundsMin();
            const auto bRange = clusters->boundsRange();
            const auto cellsBySize = clusters->cellsCountByBoundsSize();
            const auto& cfg = clusters->config();

            float boundsMinArr[3];
            float boundsRangeArr[3];
            float cellsBySizeArr[3];
            bMin.store(boundsMinArr);
            bRange.store(boundsRangeArr);
            cellsBySize.store(cellsBySizeArr);

            _device->setClusterGridParams(boundsMinArr, boundsRangeArr, cellsBySizeArr,
                cfg.cellsX, cfg.cellsY, cfg.cellsZ, cfg.maxLightsPerCell,
                clusters->lightCount());
        } else {
            // No clustered lights for THIS layer: zero the grid params so every fragment is
            // rejected, or the previously bound buffers keep lighting it.
            const float zero3[3] = {0.0f, 0.0f, 0.0f};
            _device->setClusterGridParams(zero3, zero3, zero3, 0, 0, 0, 0, 0);
        }
    }

    void Renderer::resetCulledInstances()
    {
        // A set used last frame is kept for reuse; one unused last frame belongs to a camera or
        // layer gone and is dropped (its keys are raw pointers).
        for (auto it = _culledInstances.begin(); it != _culledInstances.end();) {
            if (!it->second.used) {
                it = _culledInstances.erase(it);
                continue;
            }
            it->second.used = false;
            ++it;
        }
        // A list no camera culled from last frame: its layer is gone or draws nothing now.
        for (auto it = _cullLists.begin(); it != _cullLists.end();) {
            if (!it->second.used) {
                it = _cullLists.erase(it);
                continue;
            }
            it->second.used = false;
            ++it;
        }
        ++_cullFrame;
        _cullCameras.clear();
        _cullRequests.clear();
    }
}

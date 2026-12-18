// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <map>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/math/blueNoise.h"
#include "core/math/primitives.h"
#include "renderPassUpdateClustered.h"
#include "shadowMap.h"
#include "shadowRenderer.h"
#include "shadowRendererDirectional.h"
#include "shadowRendererLocal.h"
#include "scene/cullVersion.h"
#include "scene/layer.h"
#include "scene/scene.h"
#include "scene/lighting/lightTextureAtlas.h"
#include "scene/graphics/areaLightLuts.h"
#include "scene/lighting/worldClusters.h"

namespace visutwin::canvas
{
    class Camera;
    class CameraComponent;
    class LightTextureAtlas;
    class GraphNode;
    class MeshInstance;
    class MultiMesh;
    class RenderTarget;
    class Layer;
    class ProgramLibrary;
    class ComponentRegistry;
    class HillaireAtmosphere;

    class Renderer
    {
    public:
        Renderer(const std::shared_ptr<GraphicsDevice>& device, const std::shared_ptr<Scene>& scene);

        void renderForwardLayer(Camera* camera, RenderTarget* renderTarget, Layer* layer, bool transparent);

        /// Null outside clustered lighting.
        LightTextureAtlas* lightTextureAtlas() const { return _lightTextureAtlas.get(); }

        /// Creates the sublayer's forward shaders before the frame's first pass, so new variants
        /// compile together. Due only on the first frame and after one that built a variant.
        void prepareForwardShaders(Camera* camera, const RenderTarget* renderTarget, Layer* layer, bool transparent);

        /// Fits the directional shadows `camera` samples: every one for the designated camera,
        /// only realtime lights on its layers for any other.
        void cullShadowmaps(Camera* camera, const CameraComponent* cameraComponent = nullptr,
            bool designated = true);
        /// Fits the bounded directional shadows (Light::setShadowBounds) once a frame, under the
        /// null camera.
        void cullBoundedShadowmaps();

        /// Call once a frame, before every camera's cullLights: the flag is a union over cameras.
        void resetLightVisibility();

        /// Marks the lights the camera's frustum reaches. Runs before the shadow and cookie
        /// passes are built, which read the result.
        void cullLights(Camera* camera);

        /// Consumes SHADOWUPDATE_THISFRAME on the lights that got a shadow pass. Call once, after
        /// the frame graph is built; needsShadowRendering must stay pure.
        void consumeOneShotShadows();

        /// One (camera, layer)'s culled instances, read by both sublayers and kept across frames
        /// while its stamps match, together with each bucket's sorted order.
        struct CulledInstances
        {
            std::vector<MeshInstance*> opaque;
            std::vector<MeshInstance*> transparent;
            // Compared exactly: on the first frame the aspect can change between cull and draw.
            Frustum frustum{};
            uint64_t cullVersion = 0;   // CullVersion::forLayer of its layer
            uint32_t cullingMask = 0xFFFFFFFFu;
            bool skyVisible = true;
            bool valid = false;
            /// Culled or reused this frame.
            bool used = false;

            /// A permutation of the whole bucket; never kept for a custom sort or sort distance.
            struct SortedOrder
            {
                std::vector<MeshInstance*> instances;
                SortMode mode = SortMode::SORTMODE_NONE;
                bool valid = false;
            };
            SortedOrder opaqueOrder;
            SortedOrder transparentOrder;
        };

        /// Registers a (camera, layer) pair to cull this frame.
        void requestMeshInstanceCull(Camera* camera, Layer* layer);

        /// Culls the requested pairs, firing "precull" / "postcull" per camera. Stamps are
        /// compared after precull, so a listener may still move things.
        void executeMeshInstanceCull();

        /// Call once at the top of a frame.
        void resetCulledInstances();

        /// Mismatches found under VISUTWIN_CULL_CHECK.
        uint64_t cullCheckMismatches() const { return _cullCheckMismatches; }
        /// Layer cull lists rebuilt so far.
        uint64_t cullListBuilds() const { return _cullListBuilds; }

        /// Drops the per-frame grid assignments. The pooled grids themselves survive.
        void resetClusters();

        /// Culls now if the pair was not requested (an application's appended pass).
        const CulledInstances& culledInstances(Camera* camera, GraphNode* cameraNode, Layer* layer);

        /// For a layer whose content changed in a way nothing stamps (the picker's).
        void invalidateCulledInstances(Camera* camera, Layer* layer)
        {
            _culledInstances.erase(std::make_pair(camera, layer));
            _cullLists.erase(layer);
        }

        /// An Engine::precompile frame: no frustum test unless `frustumCulling`, no one-shot
        /// shadow consumed.
        void setPrecompileFrame(bool active, bool frustumCulling = false);
        [[nodiscard]] bool precompileFrame() const { return _precompileFrame; }

        // Passes at the end of every frame graph, while the drawable is still valid.
        void addAppendPass(const std::shared_ptr<RenderPass>& pass)
        {
            _appendPasses.push_back(pass);
        }
        void removeAppendPass(const std::shared_ptr<RenderPass>& pass)
        {
            std::erase(_appendPasses, pass);
        }
        const std::vector<std::shared_ptr<RenderPass>>& appendPasses() const { return _appendPasses; }

        // Passes at the start of every frame graph, for textures this frame's cameras sample.
        // Set a pass's enabled state before the frame is built; never render from "prerender".
        void addPrependPass(const std::shared_ptr<RenderPass>& pass)
        {
            _prependPasses.push_back(pass);
        }
        void removePrependPass(const std::shared_ptr<RenderPass>& pass)
        {
            std::erase(_prependPasses, pass);
        }
        const std::vector<std::shared_ptr<RenderPass>>& prependPasses() const { return _prependPasses; }

        /// The Hillaire atmosphere's tables, once a scene drew with them.
        [[nodiscard]] const std::shared_ptr<HillaireAtmosphere>& hillaireAtmosphere() const { return _hillaireAtmosphere; }

        // One cull per camera, into each camera's own output, before any pass draws.
        void dispatchGpuInstanceCulling(const std::vector<Camera*>& cameras);

        /// Culls the GPU-culled casters of every shadow face whose caster list is this frame's,
        /// each against its face's frustum into an output keyed by the face's shadow camera,
        /// which the face's depth-only draws bind. Call after the shadow casters are culled.
        void dispatchGpuShadowCulling();

        void dispatchGSplatSorts(const std::vector<RenderAction*>& actions);

        /// Re-culls after the depth prepass against this frame's pyramid; a no-op without one.
        void cullGpuInstancesInFrame(Camera* camera, const Matrix4& depthViewProjection);

        /// The second phase of a two-phase occlusion cull (Camera::gpuOcclusionSecondPhase): of what
        /// the graph-build cull dropped for occlusion alone, what this frame's pyramid shows, into
        /// each output's late set. A no-op without this frame's pyramid.
        void cullGpuInstancesLate(Camera* camera);

        /// While set, renderForwardLayer for this camera draws only its opaque GPU-culled instances'
        /// late sets (the late pass of a two-phase occlusion cull).
        void setLateOcclusionCamera(const Camera* camera) { _lateOcclusionCamera = camera; }

        /// Resolves an ASPECT_AUTO camera's aspect before culling.
        void resolveAutoAspectRatio(Camera* camera) const;

        /// Zero unless the camera jitters for TAA; the forward pass and prepass must agree on it.
        Vector4 ditherJitterFor(const Camera* camera);

    protected:
        ComponentRegistry* componentRegistry() const;

        void syncShadowComponentRegistry();

        std::vector<std::shared_ptr<RenderPass>> _appendPasses;
        std::vector<std::shared_ptr<RenderPass>> _prependPasses;
        // The Hillaire atmosphere's tables, made when a scene first draws with them.
        std::shared_ptr<HillaireAtmosphere> _hillaireAtmosphere;
        std::shared_ptr<GraphicsDevice> _device;

        std::shared_ptr<Scene> _scene;

        std::shared_ptr<RenderPassUpdateClustered> _renderPassUpdateClustered;

        std::unique_ptr<ShadowRendererLocal> _shadowRendererLocal;

        std::unique_ptr<LightTextureAtlas> _lightTextureAtlas;

        std::vector<Light*> _lights;


        // Per frame; the null camera holds the bounded lights.
        std::unordered_map<Camera*, std::vector<Light*>> _cameraDirShadowLights;


        ShadowRendererDirectional* shadowRendererDirectional() const { return _shadowRendererDirectional.get(); }
        ShadowRenderer* shadowRenderer() const { return _shadowRenderer.get(); }



    private:
        friend class Engine;
        friend class ShadowRenderer;
        friend struct RendererTestAccess;

        std::unique_ptr<ShadowRenderer> _shadowRenderer;

        // Advanced once a frame while a camera jitters.
        BlueNoise _blueNoise{123};
        Vector4 _blueNoiseJitter = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
        int _blueNoiseJitterVersion = -1;
        std::unique_ptr<ShadowRendererDirectional> _shadowRendererDirectional;

        // Created on the first area light.
        AreaLightLuts::Textures _areaLightLuts;

        // One grid per distinct light set (light lists are per layer). The pool survives
        // frames; the map is per frame.
        std::vector<std::unique_ptr<WorldClusters>> _clusterPool;
        std::unordered_map<uint64_t, WorldClusters*> _clustersByLightSet;
        size_t _clustersUsedThisFrame = 0;
        ClusterConfig _clusterConfig;
        bool _clusterConfigResolved = false;

        /// Decals are entries after the lights and members of the set.
        WorldClusters* clustersForLightSet(uint64_t lightSetHash,
            const std::vector<ClusterLightData>& lights, const std::vector<ClusterDecalData>& decals = {});

        /// Order-independent.
        static uint64_t lightSetHash(std::vector<const void*> members);

        /// Called for EVERY layer: a layer without lights must zero the params.
        void bindLayerClusters(const WorldClusters* clusters);

        void bindLayerClusterLights(const std::vector<ClusterLightData>& lights,
            const std::vector<const void*>& lightSetMembers, const std::vector<ClusterDecalData>& decals = {});

        bool forwardShaderPreparationDue();
        int _shaderPreparationFrame = -1;
        bool _shaderPreparationDue = false;
        bool _shaderPreparationEver = false;
        uint64_t _shaderPreparationVariantsSeen = 0;

        /// Sets the camera's frame-wide shader switches and binds what they imply.
        void configureForwardShaderFeatures(ProgramLibrary& programLibrary, const Camera& camera,
            const RenderTarget* renderTarget, bool clusteredEnabled);

        void resolveClusterConfig();

        // The pointer keys are never dereferenced, so a stale key is harmless.
        std::map<std::pair<Camera*, Layer*>, CulledInstances> _culledInstances;
        bool cullSetCurrent(const CulledInstances& set, const Camera* camera, const Layer* layer,
            const Frustum& frustum) const;
        // VISUTWIN_CULL_REUSE=0 turns reuse off.
        bool _cullReuse = true;
        // VISUTWIN_GPU_SHADOW_CULL=0 turns the shadow faces' GPU culling off.
        bool _gpuShadowCulling = true;
        bool _precompileFrame = false;
        const Camera* _lateOcclusionCamera = nullptr;
        bool _precompileFrustumCulling = false;
        CulledInstances& resolveCulledInstances(Camera* camera, GraphNode* cameraNode, Layer* layer);
        // VISUTWIN_CULL_CHECK
        bool _cullCheck = false;
        uint64_t _cullCheckMismatches = 0;
        void checkReusedCullSet(Camera* camera, GraphNode* cameraNode, Layer* layer, const CulledInstances& reused);
        // This frame's requests, in registration order.
        std::vector<Camera*> _cullCameras;
        std::map<Camera*, std::vector<Layer*>> _cullRequests;

        // No pyramid: the frustum alone.
        struct GpuCullView
        {
            Camera* camera = nullptr;
            float planes[6][4] = {};
            std::shared_ptr<HiZMapHandle> hiZ;
            Matrix4 occlusionViewProjection = Matrix4::identity();
            /// The first phase of a two-phase cull: mark what occlusion alone drops.
            bool recordRejected = false;
            /// The second phase: re-test the marked instances into the late sets.
            bool late = false;
        };
        void cullGpuInstances(const std::vector<GpuCullView>& views);
        /// One mesh instance's GPU cull for every view.
        void cullGpuMeshInstance(MeshInstance& mi, const std::vector<GpuCullView>& views, int version);
        /// One MultiMesh's members for every view; `nodeMatrix` its node's world matrix, column-major.
        void cullMultiMesh(MeshInstance& mi, const MultiMesh& multiMesh, const std::vector<GpuCullView>& views,
            const float* nodeMatrix, bool identity, float maxScale, int version);

        void cullMeshInstancesInto(Camera* camera, GraphNode* cameraNode, Layer* layer,
            CulledInstances& out);
        // All of a camera's layers: from the layers' cull lists, or by the sweep of the scene.
        void cullMeshInstances(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
            CulledInstances* const* outs, size_t layerCount);
        // One sweep of the scene for all of a camera's layers: the reference the lists must match.
        void sweepMeshInstances(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
            CulledInstances* const* outs, size_t layerCount);

        /// What the sweep reads of one instance that no camera changes, in the bucket's order.
        struct CullItem
        {
            enum Flag : uint8_t
            {
                FrustumCulled = 1 << 0,
                Skybox = 1 << 1,
                Transparent = 1 << 2,
                ReplacesSky = 1 << 3,
                OnlyCamera = 1 << 4,
                VisibilityRange = 1 << 5,
            };
            BoundingBox bounds;
            MeshInstance* instance = nullptr;
            GraphNode* node = nullptr;
            int nodeAabbVer = 0;
            uint32_t mask = 0;
            uint8_t flags = 0;
            uint8_t boundsSource = 0;   // MeshInstance::BoundsSource
        };
        /// A layer's instances a camera could draw, kept under the layer's CullVersion stamps:
        /// rebuilt when anything but a node moved, its bounds refreshed when a node did.
        struct CullList
        {
            std::vector<CullItem> items;
            uint64_t structure = 0;   // CullVersion::structure
            uint64_t version = 0;     // CullVersion::forLayer
            int layerId = 0;
            bool used = false;
            // The structure stamp moved on consecutive frames: a list would be rebuilt for one
            // cull, so the layer is swept until a frame leaves the stamp alone.
            uint64_t seenStructure = 0;
            uint64_t changedFrame = 0;
            bool churning = false;
        };
        // The pointer keys are never dereferenced.
        std::unordered_map<const Layer*, CullList> _cullLists;
        // VISUTWIN_CULL_LISTS=0 culls by the sweep of the scene instead.
        bool _cullListsEnabled = true;
        // Counts resetCulledInstances calls; from 2, so a new list is not churning.
        uint64_t _cullFrame = 2;
        uint64_t _cullListBuilds = 0;
        /// Rebuilds the given layers' lists in one pass of the scene.
        void buildCullLists(Layer* const* layers, CullList* const* lists, size_t layerCount);
        static void refreshCullListBounds(CullList& list);
        void cullFromLists(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
            CulledInstances* const* outs, size_t layerCount);
        /// Culls the layers with a list and returns the ones to sweep instead.
        void cullFromListsTimed(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
            CulledInstances* const* outs, size_t layerCount, std::vector<Layer*>& sweptLayers,
            std::vector<CulledInstances*>& sweptOuts);
        void checkCulledAgainstSweep(Camera* camera, GraphNode* cameraNode, Layer* const* layers,
            CulledInstances* const* outs, size_t layerCount);
     };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.12.2025
//
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <core/shape/boundingBox.h>

#include "clipPlanes.h"
#include "cullVersion.h"
#include "drawCommands.h"
#include "graphNode.h"
#include "mesh.h"
#include "morphInstance.h"
#include "motionHistory.h"
#include "skinInstance.h"
#include "visibilityRange.h"
#include "gsplat/gsplatInstance.h"
#include "scene/constants.h"
#include "materials/material.h"
#include "platform/graphics/stencilParameters.h"
#include "platform/graphics/vertexBuffer.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class GSplatInstance;
    class ParticleEmitter;
    class InstanceCuller;
    class MultiMesh;
    class Camera;
    class Light;
    class SkinBatchInstance;
}

namespace visutwin::canvas
{
    /**
     * @brief Renderable instance of a Mesh with its own material, transform node, and optional GPU instancing.
     * @ingroup group_scene_renderer
     */
    class MeshInstance
    {
    public:
        /// The per-instance buffer (bound at slot 5) and the instance count.
        struct InstancingData
        {
            std::shared_ptr<VertexBuffer> vertexBuffer;
            int count = 0;
        };

        MeshInstance(Mesh* mesh, Material* material, GraphNode* node = nullptr);

        // Co-owns the mesh and material, for a source (a container) that may be unloaded
        // while the instance still renders.
        MeshInstance(std::shared_ptr<Mesh> mesh, std::shared_ptr<Material> material,
                     GraphNode* node = nullptr);

        // Setters of anything the cull sweep or the draw sort reads bump the CullVersion
        // when the value changes, and so does the destructor (cull sets hold raw pointers).
        ~MeshInstance();

        BoundingBox aabb();

        Mesh* mesh() const { return _mesh; }

        Material* material() const { return _material; }

        /// Null when the instance only borrows its mesh or material.
        const std::shared_ptr<Mesh>& meshShared() const { return _meshOwned; }
        const std::shared_ptr<Material>& materialShared() const { return _materialOwned; }

        /// A copy on `node` for Entity::clone, with its own skin and morph instances. Leaves out
        /// what belongs to where the source sits: lightmap, instancing, custom AABB, batch.
        [[nodiscard]] std::unique_ptr<MeshInstance> cloneFor(GraphNode* node) const;

        /// A level of detail over the same vertices, drawing `mesh`. SHARES the source's skin and
        /// morph instances, and keeps its lightmap and instancing (they belong to the vertices).
        [[nodiscard]] std::unique_ptr<MeshInstance> cloneWithMesh(GraphNode* node, const std::shared_ptr<Mesh>& mesh) const;

        /// Borrows the new material: the caller keeps it alive.
        void setMaterial(Material* material)
        {
            if (material != _material) {
                CullVersion::bump();
            }
            _material = material;
            _materialOwned.reset();
        }

        /// Co-owns the new material.
        void setMaterial(std::shared_ptr<Material> material)
        {
            if (material.get() != _material) {
                CullVersion::bump();
            }
            _material = material.get();
            _materialOwned = std::move(material);
        }

        GraphNode* node() const { return _node; }

        bool castShadows() const { return _castShadows; }
        void setCastShadows(const bool value) { _castShadows = value; }

        /// RenderStyle. Wireframe builds the mesh's shared line list; a style the mesh has no
        /// geometry for draws solid.
        int renderStyle() const { return _renderStyle; }
        void setRenderStyle(int style);

        bool receiveShadows() const { return _receiveShadows; }
        void setReceiveShadows(const bool value) { _receiveShadows = value; }

        // Wins over the material's lightmap, so meshes sharing a material keep their own bakes.
        const std::shared_ptr<Texture>& lightMap() const { return _lightMap; }
        void setLightMap(std::shared_ptr<Texture> texture) { _lightMap = std::move(texture); }

        /// Overrides one of the material's uniforms for this instance, by the material's parameter
        /// names (Material::applyParameterOverrides). Forward draws only; textures and variants
        /// stay the material's.
        void setParameter(const std::string& name, const Material::ParameterValue& value);
        bool deleteParameter(const std::string& name);
        const Material::ParameterMap& parameters() const { return _parameters; }

        /// The visibility-range fade a draw writes into the block; jitter is the camera's dither jitter.
        struct LodFadeDraw
        {
            VisibilityState state;
            Vector3 viewer;
            float jitter[2] = {0.0f, 0.0f};
        };
        /// The material's block with the overrides, clipping planes and fade written in, or null
        /// when there is nothing to write (the material's own block is used).
        const MaterialUniforms* overriddenUniforms(const Material* material,
            const ClipPlanes* cameraClip = nullptr, const LodFadeDraw* lod = nullptr) const;
        /// Unique across materials and instances: a backend keys its reuse on (block, version).
        uint64_t overriddenUniformsVersion() const { return _overrideVersion; }

        /// World-space clipping planes (at most ClipPlanes::kMaxPlanes), applied in every pass,
        /// shadows included. A render component overwrites them with its own.
        void setClippingPlanes(std::span<const Plane> planes);
        const std::vector<Plane>& clippingPlanes() const { return _clip.planes(); }
        void setClipIntersection(bool value);
        bool clipIntersection() const { return _clip.intersection(); }
        void setClipping(const ClipPlanes& clip);
        const ClipPlanes& clipping() const { return _clip; }
        bool clipped() const { return !_clip.empty(); }

        /// Level-of-detail distances (visibilityRange.h), measured to the world bounds' centre.
        /// The fade rides in the instance's copy of its material block.
        void setVisibilityRange(const VisibilityRange& range)
        {
            bumpCullVersionIf(!(_visibilityRange == range));
            _visibilityRange = range;
        }
        const VisibilityRange& visibilityRange() const { return _visibilityRange; }
        /// The range's verdict from `viewer` (a world position).
        VisibilityState visibilityFrom(const Vector3& viewer);

        bool cull() const { return _cull; }

        /// What moves aabb(), for a holder of a copy (the renderer's cull list).
        enum class BoundsSource : uint8_t
        {
            Fixed,     ///< nothing but a setter
            Node,      ///< its node's aabbVer()
            Bones,     ///< its skin's bones: ask again whenever a node of its layers moved
            Uncached,  ///< a function of its own, or no node: ask every time
        };
        BoundsSource boundsSource() const
        {
            if (!_updateAabb) {
                return BoundsSource::Fixed;
            }
            if (_updateAabbFunc || !_node) {
                return BoundsSource::Uncached;
            }
            return _skinInstance && !_customAabb ? BoundsSource::Bones : BoundsSource::Node;
        }
        void setCull(const bool value) { bumpCullVersionIf(_cull != value); _cull = value; }

        /// The node's world transform is CLIP space (a screen-space UI element). Turns culling
        /// and shadow casting off; depth-only passes skip it.
        bool screenSpace() const { return _screenSpace; }
        void setScreenSpace(const bool value)
        {
            bumpCullVersionIf(_screenSpace != value || (value && _cull));
            _screenSpace = value;
            if (value) {
                _cull = false;
                _castShadows = false;
            }
        }

        bool visibleThisFrame() const { return _visibleThisFrame; }
        void setVisibleThisFrame(const bool value) { _visibleThisFrame = value; }

        /// Drawn only by the first forward pass of a frame that collects it (the HUD).
        bool drawOncePerFrame() const { return _drawOncePerFrame; }
        void setDrawOncePerFrame(const bool value) { _drawOncePerFrame = value; }

        bool claimDrawThisFrame(const int renderVersion)
        {
            if (!_drawOncePerFrame) {
                return true;
            }
            if (_drawnRenderVersion == renderVersion) {
                return false;
            }
            _drawnRenderVersion = renderVersion;
            return true;
        }

        /// SORTMODE_MANUAL's order, lower first.
        double drawOrder() const { return _drawOrder; }
        /// A double, so an unmask draw can sit between two elements' orders.
        void setDrawOrder(const double value) { bumpCullVersionIf(_drawOrder != value); _drawOrder = value; }

        /// Null draws with the stencil off.
        const std::shared_ptr<StencilParameters>& stencilFront() const { return _stencilFront; }
        const std::shared_ptr<StencilParameters>& stencilBack() const { return _stencilBack; }
        void setStencil(std::shared_ptr<StencilParameters> front, std::shared_ptr<StencilParameters> back)
        {
            _stencilFront = std::move(front);
            _stencilBack = std::move(back);
        }

        /// The primary sort key of every sort mode (sortKey.h), so an instance can be ordered
        /// before or after the rest of its sublayer without a layer of its own.
        static constexpr uint8_t kDefaultDrawBucket = 127;
        uint8_t drawBucket() const { return _drawBucket; }
        void setDrawBucket(const uint8_t value) { bumpCullVersionIf(_drawBucket != value); _drawBucket = value; }

        /// Written before a distance or custom sort (sortDistance.h); stale otherwise.
        float sortDistance() const { return _sortDistance; }
        void setSortDistance(const float value) { _sortDistance = value; }

        uint32_t mask() const { return _mask; }
        void setMask(const uint32_t value) { bumpCullVersionIf(_mask != value); _mask = value; }

        // Also bounds the whole instance cloud, unless a custom AABB is set or the buffer has
        // no CPU copy. DEVIATION: upstream leaves those bounds to the application.
        void setInstancing(const std::shared_ptr<VertexBuffer>& vertexBuffer, int count)
        {
            _instancingData.vertexBuffer = vertexBuffer;
            _instancingData.count = count;
            updateInstancingAabb();
            CullVersion::bump();
        }

        /// Draws from slot `slot` of the device's indirect draw buffer for `camera` (null: every
        /// camera), for this indirect frame only: set it again every frame.
        void setIndirect(const Camera* camera, int slot);
        int indirectSlotFor(const Camera* camera, uint64_t frame) const;
        /// Index count, first index and base vertex, for the kernel writing the arguments.
        std::array<int32_t, 4> getIndirectMetaData() const;

        /// Draws as a list of sub-draws for `camera` (null: every camera); persists until set
        /// again, and a `maxCount` of 0 removes it.
        DrawCommands* setMultiDraw(const Camera* camera, int maxCount);
        const DrawCommands* drawCommandsFor(const Camera* camera) const;

        /// Draws several meshes as one (MultiMesh): the instance's mesh must be `multiMesh->mesh()`.
        /// Sets the instancing, the sub-draws and the bounds from it; call again after a rebuild,
        /// and with null to drop it. Under GPU culling each member is culled with its own radius
        /// and the members drawn as one indirect multi-draw.
        void setMultiMesh(const std::shared_ptr<MultiMesh>& multiMesh);
        const std::shared_ptr<MultiMesh>& multiMesh() const { return _multiMesh; }

        const InstancingData& instancingData() const { return _instancingData; }
        int instancingCount() const { return _instancingData.count; }

        // --- GPU instance culling ---

        // Call after setInstancing, and again when the instance count changes (the outputs
        // are sized at enable time). The radius is each instance's bounding sphere, local space.
        void enableGpuInstanceCulling(GraphicsDevice* device, float boundingSphereRadius);
        /// Draws every instance again; the culled outputs are dropped.
        void disableGpuInstanceCulling();

        bool gpuCullingEnabled() const { return _gpuCullingEnabled; }

        /// Adds a Hi-Z occlusion test, for cameras that build a pyramid (requestHiZ).
        void setGpuOcclusionCulling(const bool value) { _gpuOcclusionCulling = value; }
        bool gpuOcclusionCulling() const { return _gpuOcclusionCulling; }
        /// Lets the renderer skip its sweep for GPU-culled instances when there are none.
        static int gpuCulledInstanceCount() { return GpuCullingCount::live; }
        float instanceCullRadius() const { return _instanceCullRadius; }

        /// One camera's culler and compacted visible set; with a two-phase occlusion cull also the
        /// late set, the instances this frame's pyramid revealed.
        struct GpuCullOutput
        {
            const Camera* camera = nullptr;
            std::unique_ptr<InstanceCuller> culler;
            std::shared_ptr<VertexBuffer> compacted;
            std::shared_ptr<VertexBuffer> lateCompacted;
            int culledVersion = -1;
            /// The frame whose first cull marked the instances occlusion alone dropped.
            int rejectedVersion = -1;
            int lateVersion = -1;
        };

        /// Null when the device cannot cull. Points into a list a later call may grow.
        GpuCullOutput* gpuCullOutputFor(const Camera* camera);

        /// Null when not culled for `camera` this frame: the draw takes every instance.
        const GpuCullOutput* culledOutput(const Camera* camera, int renderVersion) const;
        /// Null unless the late phase culled for `camera` this frame.
        const GpuCullOutput* lateCulledOutput(const Camera* camera, int renderVersion) const;
        /// Wraps the culler's late buffer as `output.lateCompacted` once it exists; false if it cannot.
        bool wrapLateCompacted(GpuCullOutput& output) const;

        /// Drops the outputs not culled since `oldestVersion`.
        void pruneGpuCullOutputs(int oldestVersion);
        const std::vector<GpuCullOutput>& gpuCullOutputs() const { return _gpuCullOutputs; }

        // --- GPU skinning ---

        SkinInstance* skinInstance() const { return _skinInstance.get(); }

        /// Lets a second instance draw the same mesh in the same pose.
        const std::shared_ptr<SkinInstance>& skinInstanceShared() const { return _skinInstance; }

        /// Turns culling off for a skin without per-bone AABBs (bind-pose bounds are wrong once animated).
        void setSkinInstance(const std::shared_ptr<SkinInstance>& skinInstance);

        // --- Gaussian splats ---

        GSplatInstance* gsplatInstance() const { return _gsplatInstance.get(); }
        void setGSplatInstance(const std::shared_ptr<GSplatInstance>& gsplatInstance)
        {
            _gsplatInstance = gsplatInstance;
            CullVersion::bump();
        }

        // --- GPU particles ---

        ParticleEmitter* particleEmitter() const { return _particleEmitter.get(); }
        void setParticleEmitter(const std::shared_ptr<ParticleEmitter>& emitter)
        {
            _particleEmitter = emitter;
            CullVersion::bump();
        }

        // --- App-driven storage draws ---

        /// Draws `instanceCount` instances reading an application's storage buffer and a copied
        /// parameter block. Shares the particle and splat slots: never combine with either.
        void setStorageDraw(const std::shared_ptr<VertexBuffer>& buffer, const int instanceCount,
            const void* params, const size_t paramsSize)
        {
            _storageBuffer = buffer;
            _storageDrawCount = buffer ? instanceCount : 0;
            _storageParams.assign(static_cast<const uint8_t*>(params),
                static_cast<const uint8_t*>(params) + paramsSize);
            CullVersion::bump();
        }

        const std::shared_ptr<VertexBuffer>& storageBuffer() const { return _storageBuffer; }
        int storageDrawCount() const { return _storageDrawCount; }
        const std::vector<uint8_t>& storageParams() const { return _storageParams; }

        // --- Morph targets ---

        MorphInstance* morphInstance() const { return _morphInstance.get(); }

        const std::shared_ptr<MorphInstance>& morphInstanceShared() const { return _morphInstance; }
        void setMorphInstance(const std::shared_ptr<MorphInstance>& morphInstance)
        {
            _morphInstance = morphInstance;
            _aabbVer = -1;
            CullVersion::bump();
        }

        // --- Opacity dither pattern ---

        /// The opacity dither pattern's offset in [0, 64), so overlapping dithered meshes discard
        /// different pixels. Fixed at the first draw, so a moving mesh's pattern does not jump.
        float ditherId(const Matrix4& model)
        {
            if (!_ditherId) {
                _ditherId = translationDitherId(model);
            }
            return *_ditherId;
        }
        void setDitherId(float id);
        void resetDitherId() { _ditherId.reset(); }
        /// A hash of the model's translation, in [0, 64).
        static float translationDitherId(const Matrix4& model);

        // --- Batching support (batchGroupId, visible) ---

        int batchGroupId() const { return _batchGroupId; }
        void setBatchGroupId(int id) { _batchGroupId = id; }

        bool visible() const { return _visible; }
        void setVisible(bool v) { bumpCullVersionIf(_visible != v); _visible = v; }

        /// False leaves the instance out of picking, so what is behind it is picked.
        bool pick() const { return _pick; }
        void setPick(const bool value) { _pick = value; }

        /// Drawn by this camera only (null: any camera).
        const Camera* onlyCamera() const { return _onlyCamera; }
        void setOnlyCamera(const Camera* camera) { bumpCullVersionIf(_onlyCamera != camera); _onlyCamera = camera; }

        /// Casts a shadow from this light only (null: from any light). Compared, never dereferenced.
        const Light* onlyLight() const { return _onlyLight; }
        void setOnlyLight(const Light* light) { bumpCullVersionIf(_onlyLight != light); _onlyLight = light; }
        bool castsFor(const Light* light) const { return !_onlyLight || _onlyLight == light; }

        /// A sky drawn in place of the scene's: culled for a camera that draws the scene's sky.
        bool replacesSky() const { return _replacesSky; }
        void setReplacesSky(const bool value) { bumpCullVersionIf(_replacesSky != value); _replacesSky = value; }

        /// Where the instance was a frame ago, for the motion-vector pass.
        MotionHistory& motionHistory()
        {
            if (!_motionHistory) {
                _motionHistory = std::make_unique<MotionHistory>();
            }
            return *_motionHistory;
        }
        /// Call when the instance was placed rather than moved.
        void resetMotionHistory()
        {
            if (_motionHistory) {
                _motionHistory->reset();
            }
        }

        // --- Dynamic batching support ---

        SkinBatchInstance* skinBatchInstance() const { return _skinBatchInstance; }
        void setSkinBatchInstance(SkinBatchInstance* sbi) { _skinBatchInstance = sbi; }

        bool isDynamicBatch() const { return _dynamicBatch; }
        void setDynamicBatch(bool v) { _dynamicBatch = v; }

        /// Replaces the sort distance (default: signed view depth of the bounds' centre).
        using SortDistanceCallback =
            std::function<float(const MeshInstance&, const Vector3& cameraPosition, const Vector3& cameraForward)>;
        const SortDistanceCallback& calculateSortDistance() const { return _calculateSortDistance; }
        void setCalculateSortDistance(SortDistanceCallback callback) { _calculateSortDistance = std::move(callback); CullVersion::bump(); }

        /// Node-space bounds replacing the derived ones (null clears); setCustomAabb still wins.
        void setLocalCustomAabb(const BoundingBox* aabb);
        const BoundingBox* localCustomAabb() const { return _hasLocalCustomAabb ? &_localCustomAabb : nullptr; }

        /// World-space bounds replacing the computed ones.
        void setCustomAabb(const BoundingBox& aabb) {
            bumpCullVersionIf(_updateAabb || !aabb.sameAs(_aabb));
            _aabb = aabb;
            _updateAabb = false;
            _aabbVer = -1;
        }

        /// Called by the cull sweep for every layer it visits this instance for, culled or not:
        /// the nodes its bounds are read through then stamp those layers when they move.
        void addCullLayers(const uint64_t layerBits)
        {
            if ((_cullLayers & layerBits) != layerBits || (_node && (_node->cullLayers() & layerBits) != layerBits)) {
                growCullLayers(layerBits);
            }
        }

    private:
        void growCullLayers(uint64_t layerBits);

        std::unique_ptr<MeshInstance> cloneFor(GraphNode* node, Mesh* mesh, const std::shared_ptr<Mesh>& meshOwned,
            bool copyDeformers) const;

        static void bumpCullVersionIf(const bool changed)
        {
            if (changed) {
                CullVersion::bump();
            }
        }

        void updateInstancingAabb();

        Material* _material = nullptr;
        Mesh* _mesh = nullptr;

        std::shared_ptr<Mesh> _meshOwned;
        std::shared_ptr<Material> _materialOwned;

        GraphNode* _node = nullptr;
        // CullVersion bits of the layers a cull sweep has visited this instance for.
        uint64_t _cullLayers = 0;

        BoundingBox _aabb;
        bool _updateAabb = true;
        std::function<BoundingBox&(BoundingBox&)> _updateAabbFunc = nullptr;
        struct IndirectDraw
        {
            const Camera* camera = nullptr;
            int slot = -1;
            uint64_t frame = 0;
        };
        std::vector<IndirectDraw> _indirectDraws;
        std::vector<std::pair<const Camera*, std::unique_ptr<DrawCommands>>> _drawCommands;

        BoundingBox* _customAabb = nullptr;
        BoundingBox _localCustomAabb;
        bool _hasLocalCustomAabb = false;
        // Node space; aabb() carries it to world.
        BoundingBox _instancingLocalAabb;
        SortDistanceCallback _calculateSortDistance;
        uint64_t skinBoundsVersion() const;
        // What the cached _aabb was evaluated for; _aabbVer = -1 forces a re-evaluation.
        int _aabbVer = -1;
        int _aabbMeshVer = -1;
        uint64_t _aabbSkinVer = 0;

        std::shared_ptr<SkinInstance> _skinInstance;
        std::shared_ptr<MorphInstance> _morphInstance;
        std::shared_ptr<GSplatInstance> _gsplatInstance;
        std::shared_ptr<ParticleEmitter> _particleEmitter;
        std::shared_ptr<VertexBuffer> _storageBuffer;
        std::vector<uint8_t> _storageParams;
        int _storageDrawCount = 0;
        SkinBatchInstance* _skinBatchInstance = nullptr;
        InstancingData _instancingData;
        std::shared_ptr<MultiMesh> _multiMesh;

        GraphicsDevice* _gpuCullDevice = nullptr;
        std::vector<GpuCullOutput> _gpuCullOutputs;
        float _instanceCullRadius = 0.0f;
        bool _gpuCullingEnabled = false;
        bool _gpuOcclusionCulling = false;
        // A member, so the class keeps its implicit destructor.
        struct GpuCullingCount
        {
            inline static int live = 0;
            bool counted = false;
            GpuCullingCount() = default;
            GpuCullingCount(const GpuCullingCount&) = delete;
            GpuCullingCount& operator=(const GpuCullingCount&) = delete;
            ~GpuCullingCount() { if (counted) { --live; } }
            void count() { if (!counted) { counted = true; ++live; } }
            void uncount() { if (counted) { counted = false; --live; } }
        };
        GpuCullingCount _gpuCullingCount;

        bool _castShadows = true;
        int _renderStyle = 0;  // RENDERSTYLE_SOLID
        bool _receiveShadows = true;
        std::shared_ptr<Texture> _lightMap;

        Material::ParameterMap _parameters;
        mutable bool _parametersChanged = false;
        mutable std::unique_ptr<MaterialUniforms> _overrideBlock;
        mutable const Material* _overrideMaterial = nullptr;
        mutable uint64_t _overrideMaterialVersion = 0;
        mutable uint64_t _overrideVersion = 0;
        mutable uint64_t _overrideClipVersion = 0;
        mutable uint64_t _overrideCameraClipVersion = 0;
        ClipPlanes _clip;
        mutable LodFadeDraw _overrideLod;
        mutable bool _overrideHasLod = false;
        mutable VisibilityRange _overrideLodRange;
        VisibilityRange _visibilityRange;
        bool _cull = true;
        bool _screenSpace = false;
        bool _visibleThisFrame = false;
        bool _drawOncePerFrame = false;
        int _drawnRenderVersion = -1;
        double _drawOrder = 0.0;
        std::shared_ptr<StencilParameters> _stencilFront;
        std::shared_ptr<StencilParameters> _stencilBack;
        uint8_t _drawBucket = kDefaultDrawBucket;
        float _sortDistance = 0.0f;
        uint32_t _mask = MASK_AFFECT_DYNAMIC;

        int _batchGroupId = -1;   // BatchGroup::NOID
        std::optional<float> _ditherId;
        std::unique_ptr<MotionHistory> _motionHistory;
        bool _visible = true;     // false when merged into a batch
        bool _pick = true;
        const Camera* _onlyCamera = nullptr;
        const Light* _onlyLight = nullptr;
        bool _replacesSky = false;
        bool _dynamicBatch = false;
    };
}

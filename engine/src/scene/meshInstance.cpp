// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.12.2025
//
#include "meshInstance.h"

#include "multiMesh.h"

#include "skin.h"
#include "skinInstance.h"
#include "morph.h"
#include "morphInstance.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/instanceCuller.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    float MeshInstance::translationDitherId(const Matrix4& model)
    {
        // Bit-identical to ditherIdFromHash in forward-vertex.slang: the same hash of the
        // translation's bits and the same float steps.
        float m[16];
        static_assert(sizeof(Matrix4) == sizeof(m), "Matrix4 is sixteen packed floats");
        std::memcpy(m, &model, sizeof(m));
        const uint32_t x = std::bit_cast<uint32_t>(m[12]);
        const uint32_t y = std::bit_cast<uint32_t>(m[13]);
        const uint32_t z = std::bit_cast<uint32_t>(m[14]);
        uint32_t h = (x * 0x9E3779B1u) ^ (y * 0x85EBCA77u) ^ (z * 0xC2B2AE3Du);
        // PCG output permutation.
        h = h * 747796405u + 2891336453u;
        h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
        h = (h >> 22u) ^ h;
        return 64.0f * static_cast<float>(h >> 8u) / 16777216.0f;
    }

    void MeshInstance::setDitherId(const float id)
    {
        const float wrapped = std::fmod(id, 64.0f);
        _ditherId = wrapped < 0.0f ? wrapped + 64.0f : wrapped;
    }

    MeshInstance::MeshInstance(Mesh* mesh, Material* material, GraphNode* node)
        : _material(material), _mesh(mesh), _node(node)
    {
        if (_node) {
            _node->markCullRelevant();
        }
    }

    MeshInstance::MeshInstance(std::shared_ptr<Mesh> mesh, std::shared_ptr<Material> material, GraphNode* node)
        : _material(material.get()), _mesh(mesh.get()),
          _meshOwned(std::move(mesh)), _materialOwned(std::move(material)), _node(node)
    {
        if (_node) {
            _node->markCullRelevant();
        }
    }

    MeshInstance::~MeshInstance()
    {
        CullVersion::bump();
    }

    void MeshInstance::setParameter(const std::string& name, const Material::ParameterValue& value)
    {
        if (name.empty()) {
            return;
        }
        _parameters[name] = value;
        _parametersChanged = true;
    }

    bool MeshInstance::deleteParameter(const std::string& name)
    {
        if (_parameters.erase(name) == 0) {
            return false;
        }
        _parametersChanged = true;
        return true;
    }

    VisibilityState MeshInstance::visibilityFrom(const Vector3& viewer)
    {
        if (!_visibilityRange.limits()) {
            return {};
        }
        const BoundingBox bounds = aabb();
        if (_visibilityRange.perInstance && _instancingData.vertexBuffer && _instancingData.count > 0) {
            // Each instance's origin is inside the combined bounds, so its distance lies between
            // the box's nearest point and its farthest corner.
            const Vector3 offset = (viewer - bounds.center()).abs();
            const Vector3 half = bounds.halfExtents();
            const float nearest = Vector3::max(offset - half, Vector3(0.0f)).length();
            const float farthest = (offset + half).length();
            return perInstanceVisibility(_visibilityRange, nearest, farthest);
        }
        return {_visibilityRange.fadeAt((bounds.center() - viewer).length()), false};
    }

    const MaterialUniforms* MeshInstance::overriddenUniforms(const Material* material,
        const ClipPlanes* cameraClip, const LodFadeDraw* lod) const
    {
        if (cameraClip && cameraClip->empty()) {
            cameraClip = nullptr;
        }
        // A range drawn whole writes nothing; a partial whole-instance fade or a per-instance
        // range does.
        if (lod && !lod->state.perInstance && !visibilityFadePartial(lod->state.fade)) {
            lod = nullptr;
        }
        if ((_parameters.empty() && _clip.empty() && !cameraClip && !lod) || !material) {
            return nullptr;
        }
        const auto sameLod = [&] {
            if (!lod || !_overrideHasLod) {
                return !lod && !_overrideHasLod;
            }
            return lod->state.fade == _overrideLod.state.fade &&
                lod->state.perInstance == _overrideLod.state.perInstance &&
                lod->viewer.getX() == _overrideLod.viewer.getX() && lod->viewer.getY() == _overrideLod.viewer.getY() &&
                lod->viewer.getZ() == _overrideLod.viewer.getZ() &&
                lod->jitter[0] == _overrideLod.jitter[0] && lod->jitter[1] == _overrideLod.jitter[1] &&
                _visibilityRange == _overrideLodRange;
        };
        const uint64_t clipVersion = _clip.version();
        const uint64_t cameraClipVersion = cameraClip ? cameraClip->version() : 0;
        // packedUniforms() first: it can move the material's version.
        const MaterialUniforms& base = material->packedUniforms();
        if (!_overrideBlock || _parametersChanged || material != _overrideMaterial ||
            material->uniformsVersion() != _overrideMaterialVersion || clipVersion != _overrideClipVersion ||
            cameraClipVersion != _overrideCameraClipVersion || !sameLod()) {
            if (!_overrideBlock) {
                _overrideBlock = std::make_unique<MaterialUniforms>();
            }
            *_overrideBlock = base;
            Material::applyParameterOverrides(_parameters, *_overrideBlock);
            _clip.packPlanes(_overrideBlock->clipPlanes);
            _overrideBlock->clipParams[0] = static_cast<float>(_clip.planes().size());
            _overrideBlock->clipParams[1] = _clip.intersection() ? 1.0f : 0.0f;
            if (cameraClip) {
                cameraClip->packPlanes(_overrideBlock->cameraClipPlanes);
                _overrideBlock->clipParams[2] = static_cast<float>(cameraClip->planes().size());
                _overrideBlock->clipParams[3] = cameraClip->intersection() ? 1.0f : 0.0f;
            }
            if (lod) {
                _overrideBlock->lodFadeParams[0] = lod->state.perInstance ? 0.0f : lod->state.fade;
                _overrideBlock->lodFadeParams[1] = lod->jitter[0];
                _overrideBlock->lodFadeParams[2] = lod->jitter[1];
                _overrideBlock->lodViewerParams[0] = lod->viewer.getX();
                _overrideBlock->lodViewerParams[1] = lod->viewer.getY();
                _overrideBlock->lodViewerParams[2] = lod->viewer.getZ();
                _overrideBlock->lodRangeParams[0] = _visibilityRange.fadeInStart;
                _overrideBlock->lodRangeParams[1] = _visibilityRange.fadeInEnd;
                _overrideBlock->lodRangeParams[2] = _visibilityRange.fadeOutStart;
                _overrideBlock->lodRangeParams[3] = _visibilityRange.fadeOutEnd;
                _overrideLod = *lod;
                _overrideLodRange = _visibilityRange;
            }
            _overrideHasLod = lod != nullptr;
            _overrideMaterial = material;
            _overrideMaterialVersion = material->uniformsVersion();
            _overrideClipVersion = clipVersion;
            _overrideCameraClipVersion = cameraClipVersion;
            _overrideVersion = Material::nextUniformsVersion();
            _parametersChanged = false;
        }
        return _overrideBlock.get();
    }

    void MeshInstance::setClippingPlanes(const std::span<const Plane> planes)
    {
        _clip.setPlanes(planes);
    }

    void MeshInstance::setClipIntersection(const bool value)
    {
        _clip.setIntersection(value);
    }

    void MeshInstance::setClipping(const ClipPlanes& clip)
    {
        _clip.setPlanes(clip.planes());
        _clip.setIntersection(clip.intersection());
    }

    std::unique_ptr<MeshInstance> MeshInstance::cloneWithMesh(GraphNode* node, const std::shared_ptr<Mesh>& mesh) const
    {
        if (!mesh) {
            return nullptr;
        }
        auto clone = cloneFor(node, mesh.get(), mesh, false);
        // Shares the source's skin and morph state: what animates the source animates the level.
        if (_skinInstance) {
            clone->setSkinInstance(_skinInstance);
            clone->_cull = _cull;
        }
        if (_morphInstance) {
            clone->setMorphInstance(_morphInstance);
        }
        clone->setLightMap(_lightMap);
        if (_instancingData.vertexBuffer) {
            clone->setInstancing(_instancingData.vertexBuffer, _instancingData.count);
            if (_gpuCullingEnabled && _gpuCullDevice) {
                clone->enableGpuInstanceCulling(_gpuCullDevice, _instanceCullRadius);
            }
        }
        return clone;
    }

    std::unique_ptr<MeshInstance> MeshInstance::cloneFor(GraphNode* node) const
    {
        return cloneFor(node, _mesh, _meshOwned, true);
    }

    std::unique_ptr<MeshInstance> MeshInstance::cloneFor(GraphNode* node, Mesh* mesh,
        const std::shared_ptr<Mesh>& meshOwned, const bool copyDeformers) const
    {
        auto clone = std::make_unique<MeshInstance>(mesh, _material, node);
        clone->_meshOwned = meshOwned;
        clone->_materialOwned = _materialOwned;
        clone->_castShadows = _castShadows;
        if (_hasLocalCustomAabb) {
            clone->setLocalCustomAabb(&_localCustomAabb);
        }
        clone->_renderStyle = _renderStyle;
        clone->_receiveShadows = _receiveShadows;
        clone->_cull = _cull;
        clone->_drawOncePerFrame = _drawOncePerFrame;
        clone->_pick = _pick;
        clone->_mask = _mask;
        clone->_drawBucket = _drawBucket;
        clone->_drawOrder = _drawOrder;
        clone->_calculateSortDistance = _calculateSortDistance;
        clone->_batchGroupId = _batchGroupId;
        clone->_parameters = _parameters;
        clone->_clip = _clip;
        clone->_visibilityRange = _visibilityRange;
        clone->_parametersChanged = !_parameters.empty();
        if (_multiMesh && mesh == _mesh) {
            clone->setMultiMesh(_multiMesh);
            if (_gpuCullingEnabled && _gpuCullDevice) {
                clone->enableGpuInstanceCulling(_gpuCullDevice, _instanceCullRadius);
            }
        }

        // Per-instance morph and skin state over shared data, so the clone animates on its own.
        if (!copyDeformers) {
            return clone;
        }
        if (_morphInstance) {
            auto morph = std::make_shared<MorphInstance>(_morphInstance->morph());
            for (int i = 0; i < _morphInstance->weightCount(); ++i) {
                morph->setWeight(i, _morphInstance->weight(i));
            }
            clone->setMorphInstance(morph);
        }
        if (_skinInstance) {
            auto skin = std::make_shared<SkinInstance>(_skinInstance->skin());
            skin->setBones(_skinInstance->bones());
            skin->setRootBone(_skinInstance->rootBone());
            clone->setSkinInstance(skin);
            clone->_cull = _cull;   // setSkinInstance re-derives it; keep the source's
        }
        return clone;
    }

    void MeshInstance::setLocalCustomAabb(const BoundingBox* aabb)
    {
        if (aabb) {
            _localCustomAabb = *aabb;
            _hasLocalCustomAabb = true;
            _customAabb = &_localCustomAabb;
        } else {
            _hasLocalCustomAabb = false;
            if (_customAabb == &_localCustomAabb) {
                _customAabb = nullptr;
            }
            // Instancing derives its own box once nothing overrides it.
            updateInstancingAabb();
        }
        _aabbVer = -1;
        CullVersion::bump();
    }

    void MeshInstance::updateInstancingAabb()
    {
        if (!_mesh || !_instancingData.vertexBuffer || _instancingData.count <= 0) {
            return;
        }
        // Keep an AABB the app supplied (setCustomAabb / setUpdateAabbFunc).
        if (!_updateAabb || _updateAabbFunc || (_customAabb && _customAabb != &_instancingLocalAabb)) {
            return;
        }

        const auto& format = _instancingData.vertexBuffer->format();
        const auto& storage = _instancingData.vertexBuffer->storage();
        if (!format || storage.empty()) {
            return;  // GPU-only buffer (zero-copy or GPU-written): nothing to read
        }

        const size_t stride = static_cast<size_t>(format->size());
        if (stride < static_cast<size_t>(VertexFormat::INSTANCING_MATRIX_SIZE)) {
            return;
        }
        const size_t available = storage.size() / stride;
        const size_t count = std::min(static_cast<size_t>(_instancingData.count), available);
        if (count == 0) {
            return;
        }

        // A LOCAL bound: instance matrices are in the node's space, and aabb() carries it to
        // world through the node.
        BoundingBox localAabb;
        for (size_t i = 0; i < count; ++i) {
            Matrix4 instanceMatrix;
            std::memcpy(&instanceMatrix, storage.data() + i * stride, sizeof(Matrix4));

            BoundingBox instanceAabb;
            instanceAabb.setFromTransformedAabb(_mesh->aabb(), instanceMatrix);
            if (i == 0) {
                localAabb = instanceAabb;
            } else {
                localAabb.add(instanceAabb);
            }
        }

        _instancingLocalAabb = localAabb;
        _customAabb = &_instancingLocalAabb;
        _aabbVer = -1;
    }

    void MeshInstance::enableGpuInstanceCulling(GraphicsDevice* device, float boundingSphereRadius)
    {
        if (!device) {
            spdlog::warn("[MeshInstance] enableGpuInstanceCulling called with null device");
            return;
        }
        if (!_instancingData.vertexBuffer || _instancingData.count <= 0) {
            spdlog::warn("[MeshInstance] enableGpuInstanceCulling: setInstancing() must be called first");
            return;
        }
        if (!device->supportsGpuInstanceCulling()) {
            spdlog::info("[MeshInstance] Backend does not support GPU instance culling — skipping");
            return;
        }
        // The cull kernel compacts 80-byte records (matrix + colour); a 64-byte buffer would be
        // misread, so refuse it.
        if (const auto& format = _instancingData.vertexBuffer->format();
            !format || format->size() != VertexFormat::INSTANCING_MATRIX_COLOR_SIZE) {
            spdlog::warn("[MeshInstance] GPU instance culling requires the {}-byte instance format "
                "(VertexFormat::colorInstancingFormat); culling not enabled",
                VertexFormat::INSTANCING_MATRIX_COLOR_SIZE);
            return;
        }

        // Each camera's output is made when the renderer first culls for it.
        _gpuCullDevice = device;
        _gpuCullOutputs.clear();

        _instanceCullRadius = boundingSphereRadius;
        _gpuCullingEnabled = true;
        _gpuCullingCount.count();

        spdlog::info("[MeshInstance] GPU instance culling enabled: {} instances, radius={:.2f}",
            _instancingData.count, boundingSphereRadius);
    }

    void MeshInstance::disableGpuInstanceCulling()
    {
        _gpuCullingEnabled = false;
        _gpuCullOutputs.clear();
        _gpuCullingCount.uncount();
    }

    MeshInstance::GpuCullOutput* MeshInstance::gpuCullOutputFor(const Camera* camera)
    {
        for (auto& output : _gpuCullOutputs) {
            if (output.camera == camera) {
                return &output;
            }
        }
        if (!_gpuCullingEnabled || !_gpuCullDevice || !_instancingData.vertexBuffer) {
            return nullptr;
        }

        GpuCullOutput output;
        output.camera = camera;
        output.culler = _gpuCullDevice->createInstanceCuller();
        if (!output.culler) {
            spdlog::warn("[MeshInstance] Failed to create InstanceCuller");
            return nullptr;
        }
        // Sized for every instance, so the buffer stays put while the count changes.
        output.culler->reserve(static_cast<uint32_t>(_instancingData.count));
        void* compactedNative = output.culler->compactedNativeBuffer();
        if (!compactedNative || !output.culler->indirectArgsNativeBuffer()) {
            spdlog::warn("[MeshInstance] Culler did not allocate buffers after reserve()");
            return nullptr;
        }
        // The source buffer's layout, so the vertex stage reads the compacted copy alike.
        output.compacted = _gpuCullDevice->createVertexBufferFromNativeBuffer(
            _instancingData.vertexBuffer->format(), _instancingData.count, compactedNative);
        if (!output.compacted) {
            spdlog::warn("[MeshInstance] Failed to wrap compacted buffer as VertexBuffer");
            return nullptr;
        }
        _gpuCullOutputs.push_back(std::move(output));
        return &_gpuCullOutputs.back();
    }

    const MeshInstance::GpuCullOutput* MeshInstance::culledOutput(const Camera* camera,
        const int renderVersion) const
    {
        for (const auto& output : _gpuCullOutputs) {
            if (output.camera == camera) {
                return output.culledVersion == renderVersion ? &output : nullptr;
            }
        }
        return nullptr;
    }

    const MeshInstance::GpuCullOutput* MeshInstance::lateCulledOutput(const Camera* camera,
        const int renderVersion) const
    {
        for (const auto& output : _gpuCullOutputs) {
            if (output.camera == camera) {
                return output.lateVersion == renderVersion && output.culledVersion == renderVersion &&
                    output.lateCompacted ? &output : nullptr;
            }
        }
        return nullptr;
    }

    bool MeshInstance::wrapLateCompacted(GpuCullOutput& output) const
    {
        if (output.lateCompacted) {
            return true;
        }
        void* native = output.culler ? output.culler->lateCompactedNativeBuffer() : nullptr;
        if (!native || !_gpuCullDevice || !_instancingData.vertexBuffer) {
            return false;
        }
        // Allocated once, for every instance, so the wrapper stays valid.
        output.lateCompacted = _gpuCullDevice->createVertexBufferFromNativeBuffer(
            _instancingData.vertexBuffer->format(), _instancingData.count, native);
        return output.lateCompacted != nullptr;
    }

    void MeshInstance::pruneGpuCullOutputs(const int oldestVersion)
    {
        // Safe to drop: Metal command buffers retain what they bind, Vulkan defers the destroy.
        std::erase_if(_gpuCullOutputs, [oldestVersion](const GpuCullOutput& output) {
            return output.culledVersion < oldestVersion;
        });
    }

    void MeshInstance::setSkinInstance(const std::shared_ptr<SkinInstance>& skinInstance)
    {
        _skinInstance = skinInstance;
        _aabbVer = -1;
        CullVersion::bump();
        // Without per-bone AABBs (from the GLB parser) a skinned instance's bounds are invalid
        // under animation, so culling stays off.
        if (skinInstance) {
            const auto& skin = skinInstance->skin();
            _cull = skin && skin->hasBoneAabbs();
        }
    }

    void MeshInstance::growCullLayers(const uint64_t layerBits)
    {
        _cullLayers |= layerBits;
        if (_node) {
            _node->markCullRelevant(_cullLayers);
        }
        // Bones marked before these layers were known.
        if (_skinInstance) {
            for (auto* bone : _skinInstance->bones()) {
                if (bone && bone->cullRelevant()) {
                    bone->markCullRelevant(_cullLayers);
                }
            }
        }
    }

    BoundingBox MeshInstance::aabb()
    {
        if (!_updateAabb) {
            return _aabb;
        }

        if (_updateAabbFunc) {
            return _updateAabbFunc(_aabb);
        }

        // Kept until the node, the mesh bounds or (skinned, no custom bounds) a bone moves.
        const int meshVer = _mesh ? _mesh->aabbVer() : -1;
        const bool boneBounds = _skinInstance && !_customAabb;
        const uint64_t skinVer = boneBounds ? skinBoundsVersion() : 0;
        if (_node && _aabbVer == _node->aabbVer() && _aabbMeshVer == meshVer && _aabbSkinVer == skinVer) {
            return _aabb;
        }
        const auto remember = [&] {
            if (_node) {
                _aabbVer = _node->aabbVer();
                _aabbMeshVer = meshVer;
                _aabbSkinVer = skinVer;
            }
        };

        BoundingBox localAabbStorage;
        const BoundingBox* localAabb = _customAabb;
        if (!localAabb) {
            if (boneBounds) {
                // Union of each used bone's bind-space AABB under its skin matrix: valid in any pose.
                const auto& skin = _skinInstance->skin();
                const auto& bones = _skinInstance->bones();
                if (skin && skin->hasBoneAabbs() && !bones.empty()) {
                    const auto& boneAabbs = skin->boneAabbs();
                    const auto& boneUsed = skin->boneAabbUsed();
                    const auto& inverseBinds = skin->inverseBindPose();
                    bool first = true;
                    BoundingBox worldAabb;
                    const size_t count = std::min({boneAabbs.size(), bones.size(), inverseBinds.size()});
                    for (size_t i = 0; i < count; ++i) {
                        if (!boneUsed[i] || !bones[i]) {
                            continue;
                        }
                        // A bone moving bumps the cull version.
                        bones[i]->markCullRelevant(_cullLayers);
                        BoundingBox boneWorld;
                        boneWorld.setFromTransformedAabb(boneAabbs[i],
                            bones[i]->worldTransform() * inverseBinds[i]);
                        if (first) {
                            worldAabb = boneWorld;
                            first = false;
                        } else {
                            worldAabb.add(boneWorld);
                        }
                    }
                    if (!first) {
                        _aabb = worldAabb;
                        remember();
                        return _aabb;
                    }
                }
                // Fallback: the bind-pose AABB below, invalid under animation (cull stays off).
            }

            if (_mesh) {
                localAabbStorage.setCenter(_mesh->aabb().center());
                localAabbStorage.setHalfExtents(_mesh->aabb().halfExtents());
            } else {
                localAabbStorage.setCenter(0, 0, 0);
                localAabbStorage.setHalfExtents(0, 0, 0);
            }

            // A morph grows the local bounds by its delta box, or a mesh morphed outward is
            // culled on screen. A skinned bind-pose fallback does not grow.
            if (!_skinInstance && _morphInstance && _morphInstance->morph()) {
                // Min to min, max to max.
                const BoundingBox& morphAabb = _morphInstance->morph()->aabb();
                localAabbStorage.setCenter(localAabbStorage.center() + morphAabb.center());
                localAabbStorage.setHalfExtents(localAabbStorage.halfExtents() + morphAabb.halfExtents());
            }
            localAabb = &localAabbStorage;
        }

        if (_node) {
            _aabb.setFromTransformedAabb(*localAabb, _node->worldTransform());
        }
        remember();
        return _aabb;
    }

    uint64_t MeshInstance::skinBoundsVersion() const
    {
        // aabbVer only grows, so the sum moves when any bone moves; the version and count
        // separate another bone set reaching the same sum.
        uint64_t version = (uint64_t{_skinInstance->bonesVersion()} << 32) + 1;
        for (const auto* bone : _skinInstance->bones()) {
            if (bone) {
                version += static_cast<uint32_t>(bone->aabbVer()) + 1u;
            }
        }
        return version;
    }

    void MeshInstance::setRenderStyle(const int style)
    {
        _renderStyle = style;
        if (style == RENDERSTYLE_WIREFRAME && _mesh) {
            _mesh->generateWireframe();
        }
    }

    void MeshInstance::setIndirect(const Camera* camera, const int slot)
    {
        // Stamped with the indirect frame, so a slot from an earlier frame is never drawn from.
        const auto vertexBuffer = _mesh ? _mesh->getVertexBuffer() : nullptr;
        GraphicsDevice* device = vertexBuffer ? vertexBuffer->device() : nullptr;
        const uint64_t frame = device ? device->indirectFrame() : 0;
        for (auto& draw : _indirectDraws) {
            if (draw.camera == camera) {
                draw.slot = slot;
                draw.frame = frame;
                return;
            }
        }
        _indirectDraws.push_back({camera, slot, frame});
    }

    int MeshInstance::indirectSlotFor(const Camera* camera, const uint64_t frame) const
    {
        // A slot for this camera wins over one for every camera.
        int any = -1;
        for (const auto& draw : _indirectDraws) {
            if (draw.frame != frame || draw.slot < 0) {
                continue;
            }
            if (draw.camera == camera) {
                return draw.slot;
            }
            if (!draw.camera) {
                any = draw.slot;
            }
        }
        return any;
    }

    DrawCommands* MeshInstance::setMultiDraw(const Camera* camera, const int maxCount)
    {
        std::erase_if(_drawCommands, [camera](const auto& entry) { return entry.first == camera; });
        if (maxCount <= 0) {
            return nullptr;
        }
        _drawCommands.emplace_back(camera, std::make_unique<DrawCommands>(maxCount));
        return _drawCommands.back().second.get();
    }

    void MeshInstance::setMultiMesh(const std::shared_ptr<MultiMesh>& multiMesh)
    {
        if (!multiMesh) {
            if (_multiMesh) {
                _multiMesh = nullptr;
                setMultiDraw(nullptr, 0);
                setLocalCustomAabb(nullptr);
                setInstancing(nullptr, 0);
            }
            return;
        }
        if (multiMesh->mesh().get() != _mesh || !multiMesh->instanceBuffer()) {
            spdlog::warn("[MeshInstance] setMultiMesh: build() the MultiMesh and draw its mesh()");
            return;
        }
        _multiMesh = multiMesh;
        const BoundingBox bounds = multiMesh->localAabb();
        setLocalCustomAabb(&bounds);
        setInstancing(multiMesh->instanceBuffer(), multiMesh->instanceCount());
        const DrawCommands& source = multiMesh->commands();
        DrawCommands* commands = setMultiDraw(nullptr, source.maxCount());
        for (int i = 0; i < source.maxCount(); ++i) {
            const auto& c = source.command(i);
            commands->add(i, c.count, c.instanceCount, c.first, c.baseVertex, c.firstInstance);
        }
        commands->update(source.count());
        // The culled outputs were sized for the previous instances.
        _gpuCullOutputs.clear();
        CullVersion::bump();
    }

    const DrawCommands* MeshInstance::drawCommandsFor(const Camera* camera) const
    {
        // A list for this camera wins over one for every camera.
        const DrawCommands* any = nullptr;
        for (const auto& [owner, commands] : _drawCommands) {
            if (owner == camera) {
                return commands.get();
            }
            if (!owner) {
                any = commands.get();
            }
        }
        return any;
    }

    std::array<int32_t, 4> MeshInstance::getIndirectMetaData() const
    {
        if (!_mesh) {
            return {0, 0, 0, 0};
        }
        const Primitive primitive = _mesh->getPrimitive(static_cast<size_t>(std::max(_renderStyle, 0)));
        return {primitive.count, primitive.base, primitive.baseVertex, 0};
    }
}

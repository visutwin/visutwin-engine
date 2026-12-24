// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.11.2026
//
// MetalGraphicsDevice: per-draw state, uniforms and bindings, and the draw calls.
#include <cmath>
#include "metalGraphicsDevice.h"
#include "platform/graphics/bindlessTable.h"

#include "platform/graphics/textureSamplerState.h"
#include "platform/graphics/runLoopWait.h"
#include <typeinfo>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ranges>
#include "metalTexture.h"
#include "core/scopedTimer.h"
#include "platform/graphics/screenshot.h"
#include "metalComputePipeline.h"
#include "metalIndexBuffer.h"
#include "metalShader.h"
#include "metalRenderPipeline.h"
#include "metalRenderTarget.h"
#include "metalUtils.h"
#include "metalVertexBuffer.h"
#include "platform/graphics/compute.h"
#include "platform/graphics/shader.h"
#include "platform/graphics/stencilParameters.h"
#include "platform/graphics/texture.h"
#include "scene/materials/material.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    using metal::toMetalPrimitiveType;
    using metal::toMetalCullMode;

    namespace
    {
        MTL::CompareFunction toMetalCompare(const CompareFunction function)
        {
            switch (function) {
            case CompareFunction::Never:        return MTL::CompareFunctionNever;
            case CompareFunction::Less:         return MTL::CompareFunctionLess;
            case CompareFunction::Equal:        return MTL::CompareFunctionEqual;
            case CompareFunction::LessEqual:    return MTL::CompareFunctionLessEqual;
            case CompareFunction::Greater:      return MTL::CompareFunctionGreater;
            case CompareFunction::NotEqual:     return MTL::CompareFunctionNotEqual;
            case CompareFunction::GreaterEqual: return MTL::CompareFunctionGreaterEqual;
            case CompareFunction::Always:       return MTL::CompareFunctionAlways;
            }
            return MTL::CompareFunctionAlways;
        }

        MTL::StencilOperation toMetalStencilOperation(const StencilOperation operation)
        {
            switch (operation) {
            case StencilOperation::Keep:           return MTL::StencilOperationKeep;
            case StencilOperation::Zero:           return MTL::StencilOperationZero;
            case StencilOperation::Replace:        return MTL::StencilOperationReplace;
            case StencilOperation::IncrementClamp: return MTL::StencilOperationIncrementClamp;
            case StencilOperation::DecrementClamp: return MTL::StencilOperationDecrementClamp;
            case StencilOperation::Invert:         return MTL::StencilOperationInvert;
            case StencilOperation::IncrementWrap:  return MTL::StencilOperationIncrementWrap;
            case StencilOperation::DecrementWrap:  return MTL::StencilOperationDecrementWrap;
            }
            return MTL::StencilOperationKeep;
        }

        void configureStencilDescriptor(MTL::StencilDescriptor* descriptor,
            const StencilParameters* parameters)
        {
            descriptor->setStencilCompareFunction(toMetalCompare(parameters->compareFunction()));
            descriptor->setStencilFailureOperation(toMetalStencilOperation(parameters->failOperation()));
            descriptor->setDepthFailureOperation(toMetalStencilOperation(parameters->depthFailOperation()));
            descriptor->setDepthStencilPassOperation(toMetalStencilOperation(parameters->passOperation()));
            descriptor->setReadMask(parameters->readMask());
            descriptor->setWriteMask(parameters->writeMask());
        }
    }

    constexpr int INDIRECT_ENTRY_BYTE_SIZE = 5 * 4; // 5 x 32bit


    int MetalGraphicsDevice::submitVertexBuffer(const std::shared_ptr<VertexBuffer>& vertexBuffer, int slot)
    {
        if (!vertexBuffer || !_renderPassEncoder) {
            return 0;
        }
        auto* vbBuffer = static_cast<MTL::Buffer*>(vertexBuffer->nativeBuffer());
        if (!vbBuffer) {
            spdlog::warn("Vertex buffer has no native Metal buffer bound");
            return 0;
        }

        // Slots 0 and 5 are written only here, so a buffer the encoder holds needs no rebind (the
        // command buffer retains it, so its address cannot be reused within the pass). Slot 1
        // is not cached: the scene block goes there through setVertexBytes.
        MTL::Buffer** cached = slot == 0 ? &_encoderVertexBuffer0
            : (slot == 5 ? &_encoderInstancingBuffer : nullptr);
        if (cached) {
            if (*cached == vbBuffer) {
                return 1;
            }
            *cached = vbBuffer;
        }

        _renderPassEncoder->setVertexBuffer(vbBuffer, 0, static_cast<NS::UInteger>(slot));
        return 1;
    }

    void MetalGraphicsDevice::resetEncoderStateCache()
    {
        _encoderBindlessKey = nullptr;
        _encoderBindlessResidentVersion = 0;
        _encoderLanesVersion = 0;
        _pipelineState = nullptr;
        _encoderVertexBuffer0 = nullptr;
        _encoderInstancingBuffer = nullptr;
        _encoderDepthStencilState = nullptr;
        _encoderCullMode = -1;
        _encoderStencilReferenceValid = false;
    }


    MTL::DepthStencilState* MetalGraphicsDevice::resolveDepthStencilState(const DepthState* depthState,
        StencilParameters* stencilFront, StencilParameters* stencilBack)
    {
        const bool depthTest = !depthState || depthState->depthTest();
        const bool depthWrite = !depthState || depthState->depthWrite();
        const CompareFunction depthFunc = depthState ? depthState->func() : CompareFunction::LessEqual;
        if (!stencilFront && !stencilBack) {
            // The four LessEqual combinations are prebuilt; other compares use the cache below.
            if (depthFunc == CompareFunction::LessEqual) {
                if (depthTest) {
                    return depthWrite ? _defaultDepthStencilState : _noWriteDepthStencilState;
                }
                return depthWrite ? _noTestDepthStencilState : _noTestNoWriteDepthStencilState;
            }
        }

        // One face given applies to both windings.
        StencilParameters* effectiveFront = stencilFront ? stencilFront : stencilBack;
        StencilParameters* effectiveBack = stencilBack ? stencilBack : stencilFront;

        const DepthStencilCacheKey cacheKey{
            effectiveFront ? effectiveFront->stateKey() : 0u,
            effectiveBack ? effectiveBack->stateKey() : 0u,
            depthTest, depthWrite, depthFunc};
        if (const auto it = _stencilStateCache.find(cacheKey); it != _stencilStateCache.end()) {
            return it->second;
        }

        auto* descriptor = MTL::DepthStencilDescriptor::alloc()->init();
        descriptor->setDepthCompareFunction(depthTest
            ? toMetalCompare(depthFunc) : MTL::CompareFunctionAlways);
        descriptor->setDepthWriteEnabled(depthWrite);

        MTL::StencilDescriptor* frontDescriptor = nullptr;
        MTL::StencilDescriptor* backDescriptor = nullptr;
        if (effectiveFront) {
            frontDescriptor = MTL::StencilDescriptor::alloc()->init();
            configureStencilDescriptor(frontDescriptor, effectiveFront);
            descriptor->setFrontFaceStencil(frontDescriptor);
        }
        if (effectiveBack) {
            backDescriptor = MTL::StencilDescriptor::alloc()->init();
            configureStencilDescriptor(backDescriptor, effectiveBack);
            descriptor->setBackFaceStencil(backDescriptor);
        }

        auto* state = _device->newDepthStencilState(descriptor);
        if (backDescriptor) { backDescriptor->release(); }
        if (frontDescriptor) { frontDescriptor->release(); }
        descriptor->release();
        if (!state) {
            spdlog::error("Failed to create Metal depth/stencil state");
            return nullptr;
        }
        _stencilStateCache.emplace(cacheKey, state);
        return state;
    }






    void MetalGraphicsDevice::setDepthBias(const float depthBias, const float slopeScale, const float clamp)
    {
        if (!_renderPassEncoder) return;
        _renderPassEncoder->setDepthBias(depthBias, slopeScale, clamp);
    }

    void MetalGraphicsDevice::setIndirectDrawBuffer(void* nativeBuffer)
    {
        _indirectDrawBuffer = static_cast<MTL::Buffer*>(nativeBuffer);
    }

    void MetalGraphicsDevice::setDynamicBatchPalette(const void* data, const size_t size,
        const uint64_t contentVersion)
    {
        // No device frame is open in a precompile pass: nothing may take frame memory.
        if (_precompilePass) {
            return;
        }
        // One copy a frame per content version, however many passes draw the skin.
        _pendingPaletteOffset = _paletteRing->allocate(data, size, contentVersion);
    }

    void MetalGraphicsDevice::setParticleState(const std::shared_ptr<VertexBuffer>& particles,
        const std::shared_ptr<VertexBuffer>& order, const std::shared_ptr<VertexBuffer>& meshVertices,
        const void* params, const size_t paramsSize)
    {
        if (!particles || !params || paramsSize == 0 || paramsSize > _pendingParticleParams.size()) {
            _pendingParticleBuffer = nullptr;
            _pendingParticleParamsSize = 0;
            return;
        }
        _pendingParticleBuffer = static_cast<MTL::Buffer*>(particles->nativeBuffer());
        _pendingParticleOrderBuffer = order ? static_cast<MTL::Buffer*>(order->nativeBuffer()) : nullptr;
        _pendingParticleMeshBuffer = meshVertices ? static_cast<MTL::Buffer*>(meshVertices->nativeBuffer()) : nullptr;
        std::memcpy(_pendingParticleParams.data(), params, paramsSize);
        _pendingParticleParamsSize = paramsSize;
    }

    void MetalGraphicsDevice::setGSplatState(const std::shared_ptr<VertexBuffer>& splats,
        const std::shared_ptr<VertexBuffer>& order, const std::shared_ptr<VertexBuffer>& sh,
        const void* params, const size_t paramsSize)
    {
        if (!splats || !order || !params || paramsSize == 0 || paramsSize > _pendingGSplatParams.size()) {
            _pendingGSplatBuffer = nullptr;
            _pendingGSplatOrderBuffer = nullptr;
            _pendingGSplatShBuffer = nullptr;
            _pendingGSplatParamsSize = 0;
            return;
        }
        _pendingGSplatBuffer = static_cast<MTL::Buffer*>(splats->nativeBuffer());
        _pendingGSplatOrderBuffer = static_cast<MTL::Buffer*>(order->nativeBuffer());
        _pendingGSplatShBuffer = sh ? static_cast<MTL::Buffer*>(sh->nativeBuffer()) : nullptr;
        std::memcpy(_pendingGSplatParams.data(), params, paramsSize);
        _pendingGSplatParamsSize = paramsSize;
    }

    void MetalGraphicsDevice::setMorphState(const std::shared_ptr<VertexBuffer>& deltaBuffer,
        const void* params, const size_t paramsSize)
    {
        if (!deltaBuffer || !params || paramsSize == 0 || paramsSize > _pendingMorphParams.size()) {
            _pendingMorphDeltaBuffer = nullptr;
            _pendingMorphParamsSize = 0;
            return;
        }
        _pendingMorphDeltaBuffer = static_cast<MTL::Buffer*>(deltaBuffer->nativeBuffer());
        std::memcpy(_pendingMorphParams.data(), params, paramsSize);
        _pendingMorphParamsSize = paramsSize;
    }

    size_t MetalGraphicsDevice::clusterBufferVram() const
    {
        size_t total = 0;
        for (const auto& slot : _clusterBufferSets) {
            for (const auto& set : slot) {
                total += set.lightCapacity + set.cellCapacity;
            }
        }
        return total;
    }

    void MetalGraphicsDevice::setClusterBuffers(const void* lightData, const size_t lightSize,
        const void* cellData, const size_t cellSize)
    {
        // No device frame is open in a precompile pass: the per-frame slots are not this one's.
        if (_precompilePass) {
            return;
        }
        if (!lightData || lightSize == 0 || !cellData || cellSize == 0) {
            // No grid: the stand-ins replace an earlier layer's. The last-data pointers stay, so
            // that grid bound again later in the frame reuses its pair.
            _clusterBuffersSet = false;
            bindClusterBuffersOnEncoder();
            return;
        }

        // Each grid a frame binds gets its own pair from this frame's slot: the GPU reads shared
        // storage when the frame executes, so one buffer rewritten per layer would light every
        // layer with the last grid. A grid bound again in the frame reuses its pair.
        if (lightData != _clusterLastLightData || cellData != _clusterLastCellData) {
            auto& slot = _clusterBufferSets[_clusterFrameSlot];
            if (_clusterSetsUsed >= slot.size()) {
                slot.emplace_back();
            }
            ClusterBufferSet& set = slot[_clusterSetsUsed++];
            if (!set.light || set.lightCapacity < lightSize) {
                if (set.light) {
                    set.light->release();   // a command buffer still using it retains it
                }
                set.lightCapacity = lightSize * 2;   // over-allocate to reduce reallocations
                set.light = _device->newBuffer(set.lightCapacity, MTL::ResourceStorageModeShared);
            }
            if (!set.cell || set.cellCapacity < cellSize) {
                if (set.cell) {
                    set.cell->release();
                }
                set.cellCapacity = cellSize * 2;
                set.cell = _device->newBuffer(set.cellCapacity, MTL::ResourceStorageModeShared);
            }
            if (!set.light || !set.cell) {
                return;
            }
            std::memcpy(set.light->contents(), lightData, lightSize);
            std::memcpy(set.cell->contents(), cellData, cellSize);
            _clusterLightBuffer = set.light;
            _clusterCellBuffer = set.cell;
            _clusterLastLightData = lightData;
            _clusterLastCellData = cellData;
        }
        _clusterBuffersSet = true;

        // Bound on the open encoder now: a layer binds its grid after its pass began, which
        // startRenderPass cannot see.
        bindClusterBuffersOnEncoder();
    }

    void MetalGraphicsDevice::bindClusterBuffersOnEncoder()
    {
        if (!_renderPassEncoder) {
            return;
        }
        const bool grid = _clusterBuffersSet && _clusterLightBuffer && _clusterCellBuffer;
        _renderPassEncoder->setFragmentBuffer(grid ? _clusterLightBuffer : _clusterEmptyLightBuffer, 0, 7);
        _renderPassEncoder->setFragmentBuffer(grid ? _clusterCellBuffer : _clusterEmptyCellBuffer, 0, 8);
    }

    void MetalGraphicsDevice::setClusterGridParams(const float* boundsMin, const float* boundsRange,
        const float* cellsCountByBoundsSize,
        const int cellsX, const int cellsY, const int cellsZ, const int maxLightsPerCell,
        const int numClusteredLights)
    {
        _uniformBinder.setClusterParams(boundsMin, boundsRange, cellsCountByBoundsSize,
            cellsX, cellsY, cellsZ, maxLightsPerCell, numClusteredLights);
    }

    void MetalGraphicsDevice::setTransformUniforms(const Matrix4& viewProjection, const Matrix4& model,
        const float ditherId)
    {
        if (!_renderPassEncoder) return;
        _uniformBinder.setTransformUniforms(_renderPassEncoder, _transformRing.get(), viewProjection, model,
            ditherId);
    }

    void MetalGraphicsDevice::setLightingUniforms(const Color& ambientColor, const std::vector<GpuLightData>& lights,
        const Vector3& cameraPosition, const bool enableNormalMaps, const float exposure,
        const FogParams& fogParams, const ShadowParams& shadowParams, const int toneMapping,
        const Vector3* ambientSH, const Matrix4* viewProjection, const uint32_t meshLightMask)
    {
        _uniformBinder.setLightingUniforms(ambientColor, lights, cameraPosition,
            enableNormalMaps, exposure, fogParams, shadowParams, toneMapping, ambientSH,
            viewProjection, meshLightMask);
    }

    void MetalGraphicsDevice::setReflectionProbeUniforms(Texture* cubemap, const Vector3& boxMin,
        const Vector3& boxMax, const bool boxProjection, const float intensity, const float maxLod)
    {
        _uniformBinder.setReflectionProbeUniforms(cubemap, boxMin, boxMax, boxProjection, intensity, maxLod);
    }

    void MetalGraphicsDevice::setCameraClipPlanes(const float nearClip, const float farClip)
    {
        _uniformBinder.setCameraClipPlanes(nearClip, farClip);
    }

    void MetalGraphicsDevice::setDebugShaderPass(const uint32_t mode)
    {
        _uniformBinder.setDebugShaderPass(mode);
    }

    void MetalGraphicsDevice::setEnvironmentUniforms(Texture* envAtlas, const float skyboxIntensity,
        const float skyboxMip, const Vector3& skyDomeCenter, const bool isDome,
        Texture* skyboxCubeMap)
    {
        _uniformBinder.setEnvironmentUniforms(envAtlas, skyboxIntensity, skyboxMip,
            skyDomeCenter, isDome, skyboxCubeMap);
    }

    void MetalGraphicsDevice::setAtmosphereUniforms(const void* data, const size_t size)
    {
        _uniformBinder.setAtmosphereUniforms(data, size);
    }


    uint32_t MetalGraphicsDevice::renderTargetFormatKey()
    {
        const RenderTarget* target = _renderTarget.get();
        if (!_psoFormatKeyValid || target != _psoFormatKeyTarget) {
            // dynamic_cast, NOT static_cast: the back buffer is a plain RenderTarget (key 0).
            const auto* metalTarget = dynamic_cast<const MetalRenderTarget*>(target);
            _psoFormatKey = metalTarget ? metalTarget->formatKey() : 0u;
            _psoFormatKeyTarget = target;
            _psoFormatKeyValid = true;
        }
        return _psoFormatKey;
    }

    std::optional<MetalGraphicsDevice::IndexBinding> MetalGraphicsDevice::prepareDraw(const Primitive& primitive,
        const std::shared_ptr<IndexBuffer>& indexBuffer, const bool first)
    {
        if (!_shader && _renderPassEncoder && nullVariantSkipsDraw()) {
            // A variant whose program is still compiling: left out until it is built.
            clearPendingDrawResources();
            noteDeferredDraw();
            return std::nullopt;
        }
        if (!_shader || !_renderPassEncoder) {
            clearPendingDrawResources();
            spdlog::warn("Draw skipped: shader or render encoder is not set");
            return std::nullopt;
        }

        MTL::RenderCommandEncoder* passEncoder = _renderPassEncoder;
        assert(passEncoder != nullptr);

        // A draw continuing a sequence whose first draw was skipped would use another pipeline.
        if (first) {
            _skippingDrawSequence = !bindDrawPipeline(passEncoder, primitive, indexBuffer);
        }
        if (_skippingDrawSequence) {
            clearPendingDrawResources();
            return std::nullopt;
        }
        auto indexBinding = resolveIndexBinding(indexBuffer);
        if (!indexBinding) {
            clearPendingDrawResources();
            return std::nullopt;
        }
        if (_cullMode == CullMode::CULLFACE_FRONTANDBACK) {
            clearPendingDrawResources();
            return std::nullopt;
        }
        applyEncoderCullMode(passEncoder);

        const Material* boundMaterial = material();
        UniformBlock uniforms = selectMaterialUniforms(boundMaterial);
        // A quad pass's own block takes the material slot.
        if (quadRenderActive() && !quadUniformData().empty()) {
            uniforms = {quadUniformData().data(), quadUniformData().size()};
        }
        bindPassTextures(passEncoder);
        updateReflectionUniforms();
        submitDrawUniforms(passEncoder, boundMaterial, uniforms);
        bindDrawSampler(passEncoder);
        applyDepthStencilState(passEncoder);
        bindPendingDrawResources(passEncoder);
        // Lanes first: packing them gives a new texture its index, which the table's sync must see.
        bindMapLanes(passEncoder);
        bindBindlessTable(passEncoder);
        return indexBinding;
    }

    void MetalGraphicsDevice::finishDraw(const Primitive& primitive, const int numInstances)
    {
        recordDraw(primitive, numInstances);
        // What the open command buffer holds, for endRenderPass's early commit.
        ++_openBufferDraws;
        _openBufferVertices += static_cast<uint64_t>(primitive.count) *
            static_cast<uint64_t>(std::max(numInstances, 1));
    }

    void MetalGraphicsDevice::draw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer,
                int numInstances, const int indirectSlot, const bool first, const bool last)
    {
        if (_precompilePass) {
            requestDrawPipeline(primitive, indexBuffer);
            if (last) {
                clearVertexBuffer();
            }
            return;
        }
        const auto indexBinding = prepareDraw(primitive, indexBuffer, first);
        if (!indexBinding) {
            if (last) {
                clearVertexBuffer();
            }
            return;
        }
        encodeDraw(_renderPassEncoder, primitive, *indexBinding, numInstances, indirectSlot);
        finishDraw(primitive, numInstances);

        if (last) {
            // What the ENCODER holds stays: the next draw compares against it.
            clearVertexBuffer();
        }
    }

    void MetalGraphicsDevice::multiDraw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer,
        const std::span<const MultiDrawCommand> commands)
    {
        if (commands.empty()) {
            return;
        }
        if (_precompilePass) {
            requestDrawPipeline(primitive, indexBuffer);
            clearVertexBuffer();
            return;
        }
        // Metal has no multi-draw call: the state is bound once, then each sub-draw is encoded.
        const auto indexBinding = prepareDraw(primitive, indexBuffer, true);
        if (!indexBinding) {
            clearVertexBuffer();
            return;
        }
        for (const MultiDrawCommand& command : commands) {
            const Primitive narrowed = narrowedPrimitive(primitive, command);
            encodeDraw(_renderPassEncoder, narrowed, *indexBinding, command.instanceCount, -1);
            finishDraw(narrowed, command.instanceCount);
        }
        clearVertexBuffer();
    }

    void MetalGraphicsDevice::multiDrawIndirect(const Primitive& primitive,
        const std::shared_ptr<IndexBuffer>& indexBuffer, const int firstSlot, const int drawCount)
    {
        MTL::Buffer* buffer = _indirectDrawBuffer;
        _indirectDrawBuffer = nullptr;
        if (drawCount <= 0 || firstSlot < 0 || !indexBuffer || !buffer) {
            clearVertexBuffer();
            return;
        }
        if (_precompilePass) {
            requestDrawPipeline(primitive, indexBuffer);
            clearVertexBuffer();
            return;
        }
        // No multi-draw call: the state is bound once, then each command is an indirect draw.
        const auto indexBinding = prepareDraw(primitive, indexBuffer, true);
        if (!indexBinding) {
            clearVertexBuffer();
            return;
        }
        for (int i = 0; i < drawCount; ++i) {
            _indirectDrawBuffer = buffer;   // consumed by each encode
            encodeDraw(_renderPassEncoder, primitive, *indexBinding, 0, firstSlot + i);
            finishDraw(primitive, 0);
        }
        _indirectDrawBuffer = nullptr;
        clearVertexBuffer();
    }

    const std::shared_ptr<VertexBuffer>* MetalGraphicsDevice::instancingVertexBuffer() const
    {
        for (size_t i = 2; i < _vertexBuffers.size(); ++i) {
            if (_vertexBuffers[i] && _vertexBuffers[i]->format() &&
                _vertexBuffers[i]->format()->isInstancing()) {
                return &_vertexBuffers[i];
            }
        }
        return nullptr;
    }

    void MetalGraphicsDevice::requestDrawPipeline(const Primitive& primitive,
        const std::shared_ptr<IndexBuffer>& indexBuffer)
    {
        if (!_shader || !_blendState || !_renderPipeline) {
            return;
        }
        // The same inputs bindDrawPipeline gives get(), so the draw finds this pipeline.
        const auto& vb0 = _vertexBuffers.size() > 0 ? _vertexBuffers[0] : _nullVertexBuffer;
        const auto& vb1 = _vertexBuffers.size() > 1 ? _vertexBuffers[1] : _nullVertexBuffer;
        const std::shared_ptr<VertexBuffer>* instancingVBPtr = instancingVertexBuffer();
        const int ibFormat = indexBuffer ? indexBuffer->format() : -1;
        _renderPipeline->request(primitive,
            vb0 != nullptr ? vb0->format() : nullptr,
            vb1 != nullptr ? vb1->format() : nullptr,
            ibFormat, _shader, _renderTarget, _bindGroupFormats, _blendState,
            instancingVBPtr ? (*instancingVBPtr)->format() : nullptr,
            renderTargetFormatKey());
    }

    void MetalGraphicsDevice::onBeginPrecompilePass(RenderPass* renderPass)
    {
        // The target the pass would begin with, so the pipelines match its formats.
        _psoFormatKeyValid = false;
        const std::shared_ptr<RenderTarget> activeTarget =
            (renderPass && renderPass->renderTarget()) ? renderPass->renderTarget() : backBuffer();
        setRenderTarget(activeTarget);
        if (const auto offscreenTarget = std::dynamic_pointer_cast<MetalRenderTarget>(activeTarget)) {
            offscreenTarget->ensureAttachments();
        }
    }

    void MetalGraphicsDevice::onEndPrecompilePass()
    {
        _psoFormatKeyValid = false;
    }

    int MetalGraphicsDevice::precompilePendingCount() const
    {
        return _renderPipeline ? _renderPipeline->pendingCount() : 0;
    }

    int MetalGraphicsDevice::precompilePipelineRequests() const
    {
        return _renderPipeline ? _renderPipeline->requestCount() : 0;
    }

    void MetalGraphicsDevice::waitPrecompileIdle()
    {
        if (_renderPipeline) {
            _renderPipeline->waitIdle();
        }
    }

    bool MetalGraphicsDevice::bindDrawPipeline(MTL::RenderCommandEncoder* passEncoder, const Primitive& primitive,
        const std::shared_ptr<IndexBuffer>& indexBuffer)
    {
        const auto& vb0 = _vertexBuffers.size() > 0 ? _vertexBuffers[0] : _nullVertexBuffer;
        const auto& vb1 = _vertexBuffers.size() > 1 ? _vertexBuffers[1] : _nullVertexBuffer;

        const std::shared_ptr<VertexBuffer>* instancingVBPtr = instancingVertexBuffer();

        if (vb0) {
            const int vbSlot = submitVertexBuffer(vb0, 0);
            if (vb1) {
                submitVertexBuffer(vb1, vbSlot);
            }
        }

        if (instancingVBPtr) {
            submitVertexBuffer(*instancingVBPtr, 5);
        }

        const int ibFormat = indexBuffer ? indexBuffer->format() : -1;
        const auto instFmt = instancingVBPtr ? (*instancingVBPtr)->format() : nullptr;
        if (drawMayDefer()) {
            MTL::RenderPipelineState* ready = _renderPipeline->tryGet(primitive,
                vb0 != nullptr ? vb0->format() : nullptr, vb1 != nullptr ? vb1->format() : nullptr,
                ibFormat, _shader, _renderTarget, _bindGroupFormats, _blendState, instFmt, renderTargetFormatKey());
            if (!ready) {
                noteDeferredDraw();
                return false;
            }
            if (_pipelineState != ready) {
                _pipelineState = ready;
                passEncoder->setRenderPipelineState(ready);
            }
            return true;
        }
        MTL::RenderPipelineState* pipelineState = _renderPipeline->get(primitive,
            vb0 != nullptr ? vb0->format() : nullptr,
            vb1 != nullptr ? vb1->format() : nullptr,
            ibFormat, _shader, _renderTarget, _bindGroupFormats, _blendState, _depthState,
            _cullMode, _stencilEnabled, _stencilFront, _stencilBack, instFmt,
            renderTargetFormatKey());
        if (!pipelineState) {
            spdlog::error("Draw skipped: failed to create/render pipeline state");
            return false;
        }

        // _pipelineState is what the encoder holds until the pass ends; never clear it per draw.
        // Borrowed from the pipeline cache: never release() it.
        if (_pipelineState != pipelineState) {
            _pipelineState = pipelineState;
            passEncoder->setRenderPipelineState(pipelineState);
        }
        return true;
    }

    std::optional<MetalGraphicsDevice::IndexBinding> MetalGraphicsDevice::resolveIndexBinding(
        const std::shared_ptr<IndexBuffer>& indexBuffer)
    {
        IndexBinding binding;
        if (!indexBuffer) {
            return binding;
        }
        binding.buffer = static_cast<MTL::Buffer*>(indexBuffer->nativeBuffer());
        if (!binding.buffer) {
            spdlog::warn("Draw skipped: index buffer has no native Metal buffer");
            return std::nullopt;
        }
        switch (indexBuffer->format()) {
        case INDEXFORMAT_UINT16:
            binding.type = MTL::IndexTypeUInt16;
            break;
        case INDEXFORMAT_UINT32:
            binding.type = MTL::IndexTypeUInt32;
            break;
        case INDEXFORMAT_UINT8:
            // Metal does not support uint8 indices directly.
            spdlog::warn("Draw skipped: uint8 index buffers are not supported on Metal");
            return std::nullopt;
        default:
            binding.type = MTL::IndexTypeUInt16;
            break;
        }
        return binding;
    }

    void MetalGraphicsDevice::applyEncoderCullMode(MTL::RenderCommandEncoder* passEncoder)
    {
        // The winding is set once per pass (startRenderPass); the cull mode when it changes.
        if (const int cullMode = static_cast<int>(_cullMode); cullMode != _encoderCullMode) {
            passEncoder->setCullMode(toMetalCullMode(_cullMode));
            _encoderCullMode = cullMode;
        }
    }

    MetalGraphicsDevice::UniformBlock MetalGraphicsDevice::selectMaterialUniforms(const Material* boundMaterial)
    {
        // Shared by every draw with no material, so the binder uploads it once per pass.
        static const MaterialUniforms defaultMaterialUniforms{};

        // A material's custom block if it has one, otherwise its packed block. Its maps are read
        // through the map lanes, not bound here.
        UniformBlock uniforms{&defaultMaterialUniforms, sizeof(MaterialUniforms)};
        if (!boundMaterial) {
            return uniforms;
        }

        // Mirrors submitPerDrawUniforms' reuse test: an unchanged material's block is not read,
        // so it is not packed either.
        const bool materialChanged = _uniformBinder.isMaterialChanged(boundMaterial);

        size_t customSize = 0;
        const void* customData = boundMaterial->customUniformData(customSize);
        if (customData && customSize > 0) {
            uniforms = {customData, customSize};
        } else if (instanceMaterialUniforms()) {
            // Always handed over: its ring reuse is keyed on this block, not on the material.
            uniforms.data = instanceMaterialUniforms();
        } else if (materialChanged) {
            uniforms.data = &boundMaterial->packedUniforms();
        }
        return uniforms;
    }


    void MetalGraphicsDevice::bindMapLanes(MTL::RenderCommandEncoder* passEncoder)
    {
        // Issued only when the lanes differ from what the encoder holds.
        const MaterialMapLanes& lanes = drawMapLanes();
        if (drawMapLanesVersion() == _encoderLanesVersion) {
            return;
        }
        passEncoder->setVertexBytes(&lanes, sizeof(lanes), kBindlessLanesMetalBufferSlot);
        passEncoder->setFragmentBytes(&lanes, sizeof(lanes), kBindlessLanesMetalBufferSlot);
        _encoderLanesVersion = drawMapLanesVersion();
    }

    void MetalGraphicsDevice::bindPassTextures(MTL::RenderCommandEncoder* passEncoder)
    {
        if (quadRenderActive()) {
            _textureBinder.bindQuadTextures(passEncoder, quadTextureBindings());
            return;
        }
        _textureBinder.bindSceneTextures(passEncoder,
            _uniformBinder.envAtlasTexture(), _uniformBinder.shadowTexture(),
            _uniformBinder.skyboxCubeMapTexture(),
            reflectionMap(), reflectionDepthMap(), ssaoForwardTexture(),
            _areaLightLut1, _areaLightLut2, sceneColorMap(),
            _uniformBinder.reflectionProbeCubeTexture(), sceneDepthGrabMap());
        // The second directional shadow map; the shader gates on the slot's flag.
        _textureBinder.bindCached(passEncoder, 35, _uniformBinder.shadowTexture1());
        // The same two maps at the VSM moments slots: one library cannot give a slot two types.
        _textureBinder.bindCached(passEncoder, 39, _uniformBinder.shadowTexture());
        _textureBinder.bindCached(passEncoder, 40, _uniformBinder.shadowTexture1());
        _textureBinder.bindLocalShadowTextures(passEncoder,
            _uniformBinder.localShadowTexture0(), _uniformBinder.localShadowTexture1());
        // VSM spot maps (EVSM moments, a colour format) beside the depth slots.
        _textureBinder.bindCached(passEncoder, 37, _uniformBinder.localVsmTexture0());
        _textureBinder.bindCached(passEncoder, 38, _uniformBinder.localVsmTexture1());
        _textureBinder.bindOmniShadowTextures(passEncoder,
            _uniformBinder.omniShadowCube0(), _uniformBinder.omniShadowCube1());
        _textureBinder.bindCookieTextures(passEncoder,
            _uniformBinder.cookieTexture2D0(), _uniformBinder.cookieTexture2D1(),
            _uniformBinder.cookieTextureCube0(), _uniformBinder.cookieTextureCube1());
        // Clustered spot-shadow atlas (depth texture2d_array) at slot 26.
        if (_clusterShadowAtlas) {
            _textureBinder.bindCached(passEncoder, 26, _clusterShadowAtlas);
        }
        // Bound for the cookie pass too, which draws into it; its shader does not read slot 36.
        if (_clusterCookieAtlas) {
            _textureBinder.bindCached(passEncoder, 36, _clusterCookieAtlas);
        }
        // The application's texture for its chunk overrides (UserShaderData).
        _textureBinder.bindCached(passEncoder, 46, _userShaderTexture);
    }

    void MetalGraphicsDevice::updateReflectionUniforms()
    {
        _uniformBinder.setScreenResolution(vw(), vh());

        const auto& rbp = reflectionBlurParams();
        _uniformBinder.setReflectionBlurParams(
            rbp.intensity, rbp.blurAmount, rbp.fadeStrength, rbp.angleFade,
            rbp.fadeColor.r, rbp.fadeColor.g, rbp.fadeColor.b);
        _uniformBinder.setReflectionDepthParams(rbp.planeDistance, rbp.heightRange, reflectionMap() != nullptr,
            reflectionDepthMap() != nullptr);
        _uniformBinder.setGrabFlags(sceneColorMap() != nullptr, sceneDepthGrabMap() != nullptr);
    }

    void MetalGraphicsDevice::submitDrawUniforms(MTL::RenderCommandEncoder* passEncoder,
        const Material* boundMaterial, const UniformBlock& uniforms)
    {
        // Reuse keys: a quad block is never keyed on the material (consecutive quad draws would
        // share one block); a draw with neither carries the shared default block; an instance's
        // override block is keyed on itself and its version. AGENTS.md, Metal quad draws.
        const void* uniformKey = nullptr;
        uint64_t uniformVersion = boundMaterial ? boundMaterial->uniformsVersion() : 0;
        if (!(quadRenderActive() && !quadUniformData().empty())) {
            uniformKey = boundMaterial ? static_cast<const void*>(boundMaterial)
                : MetalUniformBinder::sharedDefaultBlockKey();
            if (boundMaterial && uniforms.data == instanceMaterialUniforms()) {
                uniformKey = instanceMaterialUniforms();
                uniformVersion = instanceMaterialUniformsVersion();
            }
        }
        _uniformBinder.submitPerDrawUniforms(passEncoder, _uniformRing.get(),
            uniformKey, uniformVersion, uniforms.data, uniforms.size, hdrPass(), contactShadowLane(), hiZForwardLane(),
            atmosphereLutBinding());
    }

    void MetalGraphicsDevice::bindDrawSampler(MTL::RenderCommandEncoder* passEncoder)
    {
        // A quad pass gets the clamping post sampler at slot 0 (the default one REPEATS, wrapping
        // taps at the frame edge) and at the Slang programs' slots below; any other draw the
        // default sampler, its maps' samplers coming from the bindless table.
        const bool quad = quadRenderActive();
        _textureBinder.bindDrawSamplers(passEncoder, quad ? _postSampler : _defaultSampler);
        if (!quad) {
            // The forward program's scene samplers (forward-fragment-head.slang).
            _textureBinder.bindSamplerCached(passEncoder, 7, _postSampler);
            _textureBinder.bindSamplerCached(passEncoder, 8, _quadPointSampler);
            _textureBinder.bindSamplerCached(passEncoder, 9, _quadCompareSampler);
            _textureBinder.bindSamplerCached(passEncoder, 10, _postSampler);
        }
        if (quad) {
            // Slang quad programs read these (bindings.slang): the nearest and comparison
            // samplers at 1 and 2, and each input's own slot in the two per-input ranges.
            _textureBinder.bindSamplerCached(passEncoder, 1, _quadPointSampler);
            _textureBinder.bindSamplerCached(passEncoder, 2, _quadCompareSampler);
            for (int n = 0; n < MetalTextureBinder::kQuadInputCount; ++n) {
                Texture* input = quadTextureBinding(static_cast<size_t>(n));
                MTL::SamplerState* sampler = input && quadTextureOwnSampler(static_cast<size_t>(n))
                    ? _samplerCache.get(textureSamplerState(*input, maxAnisotropy())) : _postSampler;
                _textureBinder.bindSamplerCached(passEncoder, MetalTextureBinder::kQuadLinearSamplerBase + n,
                    sampler ? sampler : _postSampler);
            }
            for (int n = 0; n < MetalTextureBinder::kQuadPointInputs; ++n) {
                _textureBinder.bindSamplerCached(passEncoder, MetalTextureBinder::kQuadPointSamplerBase + n, _quadPointSampler);
            }
        }

        _textureBinder.markClean();
    }

    void MetalGraphicsDevice::applyDepthStencilState(MTL::RenderCommandEncoder* passEncoder)
    {
        // Resolved on every draw, so no earlier draw's state leaks in; issued when it differs.
        MTL::DepthStencilState* drawDepthState = _passHasDepth
            ? resolveDepthStencilState(_depthState.get(), _stencilEnabled ? _stencilFront.get() : nullptr,
                  _stencilEnabled ? _stencilBack.get() : nullptr)
            : _noTestNoWriteDepthStencilState;
        if (drawDepthState && drawDepthState != _encoderDepthStencilState) {
            passEncoder->setDepthStencilState(drawDepthState);
            _encoderDepthStencilState = drawDepthState;
        }
        if (_stencilEnabled && (_stencilFront || _stencilBack)) {
            const auto* front = _stencilFront ? _stencilFront.get() : _stencilBack.get();
            const auto* back = _stencilBack ? _stencilBack.get() : _stencilFront.get();
            const uint32_t frontReference = front->reference();
            const uint32_t backReference = back->reference();
            if (!_encoderStencilReferenceValid || frontReference != _encoderStencilReferenceFront ||
                backReference != _encoderStencilReferenceBack) {
                passEncoder->setStencilReferenceValues(frontReference, backReference);
                _encoderStencilReferenceFront = frontReference;
                _encoderStencilReferenceBack = backReference;
                _encoderStencilReferenceValid = true;
            }
        }
    }

    void MetalGraphicsDevice::clearPendingDrawResources()
    {
        _pendingPaletteOffset = SIZE_MAX;
        _pendingMorphDeltaBuffer = nullptr;
        _pendingMorphParamsSize = 0;
        _pendingParticleBuffer = nullptr;
        _pendingParticleOrderBuffer = nullptr;
        _pendingParticleMeshBuffer = nullptr;
        _pendingParticleParamsSize = 0;
        _pendingGSplatBuffer = nullptr;
        _pendingGSplatOrderBuffer = nullptr;
        _pendingGSplatShBuffer = nullptr;
        _pendingGSplatParamsSize = 0;
        _indirectDrawBuffer = nullptr;
    }

    void MetalGraphicsDevice::bindPendingDrawResources(MTL::RenderCommandEncoder* passEncoder)
    {
        // Each binding is one-shot: consumed by this draw and cleared.

        // Palette (slot 6): the buffer is bound per pass in startRenderPass, only the offset here.
        if (_pendingPaletteOffset != SIZE_MAX) {
            passEncoder->setVertexBufferOffset(_pendingPaletteOffset, 6);
            _pendingPaletteOffset = SIZE_MAX;
        }

        // Morph targets (slots 9/10).
        if (_pendingMorphDeltaBuffer) {
            passEncoder->setVertexBuffer(_pendingMorphDeltaBuffer, 0, 9);
            passEncoder->setVertexBytes(_pendingMorphParams.data(), _pendingMorphParamsSize, 10);
            _pendingMorphDeltaBuffer = nullptr;
            _pendingMorphParamsSize = 0;
        }

        // Particle emitter (slots 7/8/9/11). The order and mesh slots always carry a buffer (the
        // shader declares them); the params reach the fragment stage too.
        if (_pendingParticleBuffer) {
            passEncoder->setVertexBuffer(_pendingParticleBuffer, 0, 7);
            passEncoder->setVertexBuffer(_pendingParticleOrderBuffer ? _pendingParticleOrderBuffer
                                                                     : _pendingParticleBuffer, 0, 8);
            passEncoder->setVertexBuffer(_pendingParticleMeshBuffer ? _pendingParticleMeshBuffer
                                                                    : _pendingParticleBuffer, 0, 9);
            passEncoder->setVertexBytes(_pendingParticleParams.data(), _pendingParticleParamsSize, 11);
            passEncoder->setFragmentBytes(_pendingParticleParams.data(), _pendingParticleParamsSize, 11);
            _pendingParticleBuffer = nullptr;
            _pendingParticleOrderBuffer = nullptr;
            _pendingParticleMeshBuffer = nullptr;
            _pendingParticleParamsSize = 0;
        }

        // Gaussian splats (slots 7/8/12/11).
        if (_pendingGSplatBuffer && _pendingGSplatOrderBuffer) {
            passEncoder->setVertexBuffer(_pendingGSplatBuffer, 0, 7);
            passEncoder->setVertexBuffer(_pendingGSplatOrderBuffer, 0, 8);
            if (_pendingGSplatShBuffer) {
                passEncoder->setVertexBuffer(_pendingGSplatShBuffer, 0, 12);
            }
            passEncoder->setVertexBytes(_pendingGSplatParams.data(), _pendingGSplatParamsSize, 11);
            _pendingGSplatBuffer = nullptr;
            _pendingGSplatOrderBuffer = nullptr;
            _pendingGSplatShBuffer = nullptr;
            _pendingGSplatParamsSize = 0;
        }
    }

    void MetalGraphicsDevice::encodeDraw(MTL::RenderCommandEncoder* passEncoder, const Primitive& primitive,
        const IndexBinding& index, const int numInstances, const int indirectSlot)
    {
        const auto primitiveType = toMetalPrimitiveType(primitive.type);

        if (indirectSlot >= 0 && _indirectDrawBuffer) {
            const auto indirectOffset = static_cast<NS::UInteger>(indirectSlot * INDIRECT_ENTRY_BYTE_SIZE);
            if (index.buffer) {
                passEncoder->drawIndexedPrimitives(
                    primitiveType, index.type, index.buffer, 0,
                    _indirectDrawBuffer, indirectOffset);
            } else {
                passEncoder->drawPrimitives(
                    primitiveType, _indirectDrawBuffer, indirectOffset);
            }
            _indirectDrawBuffer = nullptr;  // Consumed
            return;
        }

        if (index.buffer) {
            const auto indexElementSize = (index.type == MTL::IndexTypeUInt32) ? 4 : 2;
            const auto indexBufferOffset = static_cast<NS::UInteger>(primitive.base * indexElementSize);
            passEncoder->drawIndexedPrimitives(
                primitiveType,
                static_cast<NS::UInteger>(primitive.count),
                index.type,
                index.buffer,
                indexBufferOffset,
                static_cast<NS::UInteger>(numInstances),
                static_cast<NS::Integer>(primitive.baseVertex),
                static_cast<NS::UInteger>(primitive.firstInstance)
            );
        } else {
            passEncoder->drawPrimitives(
                primitiveType,
                static_cast<NS::UInteger>(primitive.base),
                static_cast<NS::UInteger>(primitive.count),
                static_cast<NS::UInteger>(numInstances),
                static_cast<NS::UInteger>(primitive.firstInstance)
            );
        }
    }
}

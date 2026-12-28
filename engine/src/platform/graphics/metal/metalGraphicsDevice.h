// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.09.2025
//
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>
#include <Metal/Metal.hpp>
#include <Foundation/NSAutoreleasePool.hpp>
#include "QuartzCore/CAMetalDrawable.hpp"
#include "QuartzCore/CAMetalLayer.hpp"
#include <SDL3/SDL.h>

#include "metalBindGroupFormat.h"
#include "metalGpuProfiler.h"
#include "metalFrameGate.h"
#include "metalPaletteRingBuffer.h"
#include "metalSamplerCache.h"
#include "platform/graphics/bindlessResidency.h"
#include "platform/graphics/bindlessTable.h"
#include "metalTextureBinder.h"
#include "metalUniformBinder.h"
#include "metalUniformRingBuffer.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/gpu.h"

namespace visutwin::canvas
{
    class Compute;
    class MetalMarchingCubesPass;
    class MetalRenderPipeline;
    class MetalComputePipeline;
    class MetalRenderTarget;

    /// Metal implementation of the graphics device.
    class MetalGraphicsDevice : public GraphicsDevice
    {
        friend class MetalMarchingCubesPass;

    public:
        MetalGraphicsDevice(const GraphicsDeviceOptions& options);
        ~MetalGraphicsDevice();

        void multiDraw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer,
            std::span<const MultiDrawCommand> commands) override;
        void multiDrawIndirect(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer,
            int firstSlot, int drawCount) override;
        void draw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer = nullptr,
            int numInstances = 1, int indirectSlot = -1, bool first = true, bool last = true) override;
        void setTransformUniforms(const Matrix4& viewProjection, const Matrix4& model,
            float ditherId = 0.0f) override;
        void setLightingUniforms(const Color& ambientColor, const std::vector<GpuLightData>& lights,
            const Vector3& cameraPosition, bool enableNormalMaps, float exposure,
            const FogParams& fogParams = FogParams{}, const ShadowParams& shadowParams = ShadowParams{},
            int toneMapping = 0, const Vector3* ambientSH = nullptr,
            const Matrix4* viewProjection = nullptr, uint32_t meshLightMask = MASK_AFFECT_DYNAMIC) override;
        void setReflectionProbeUniforms(Texture* cubemap, const Vector3& boxMin,
            const Vector3& boxMax, bool boxProjection, float intensity, float maxLod) override;
        void setCameraClipPlanes(float nearClip, float farClip) override;
        void setDebugShaderPass(uint32_t mode) override;
        void setEnvironmentUniforms(Texture* envAtlas, float skyboxIntensity, float skyboxMip,
            const Vector3& skyDomeCenter = Vector3(0,0,0), bool isDome = false,
            Texture* skyboxCubeMap = nullptr) override;
        void setSkyboxRotation(const Quaternion& rotation) override { _uniformBinder.setSkyboxRotation(rotation); }
        void setDitherJitter(const Vector4& jitter) override { _uniformBinder.setDitherJitter(jitter); }
        void setUserShaderData(const UserShaderData& data) override
        {
            _uniformBinder.setUserData(data.values);
            _userShaderTexture = data.texture;
        }
        void setProbeVolumeData(const ProbeVolumeBlock& block) override { _uniformBinder.setProbeVolume(block); }

        void setAreaLightLuts(Texture* lut1, Texture* lut2) override
        {
            _areaLightLut1 = lut1;
            _areaLightLut2 = lut2;
        }

        void setClusterShadowAtlas(Texture* atlas) override
        {
            _clusterShadowAtlas = atlas;
        }

        void setClusterCookieAtlas(Texture* atlas) override
        {
            _clusterCookieAtlas = atlas;
        }

        void copyRenderTarget(RenderTarget* source, Texture* colorDestination,
            Texture* depthDestination) override;
        void generateMipmaps(Texture* texture) override;

        // Blits a region of one texture into another in the open command buffer; false inside
        // a render pass. Submitted with the frame or offline scope it is part of, alone otherwise.
        bool encodeTextureCopy(MTL::Texture* source, MTL::Texture* destination,
            const gpu::TextureCopyRegion& region);
        /// As encodeTextureCopy, from host data staged here.
        bool encodeTextureWrite(MTL::Texture* destination, std::span<const gpu::TextureWriteRegion> regions,
            size_t bytesPerPixel);

        // Texture::readAsync: blitted at frame end, delivered at a later frame start once
        // that buffer has completed.
        void queueReadback(MTL::Texture* texture, const gpu::TextureReadRegion& region, uint32_t bytesPerPixel,
            gpu::TextureReadCallback callback);

        /// Depth-stencil (UI masks); a depth grab of the back buffer allocates this format.
        PixelFormat backBufferDepthFormat() const override
        {
            return PixelFormat::PIXELFORMAT_DEPTHSTENCIL;
        }
        // A blit needs matching formats.
        PixelFormat backBufferColorFormat() const override
        {
            return _backBufferPixelFormat == MTL::PixelFormatRGBA16Float ? PixelFormat::PIXELFORMAT_RGBA16F
                                                                       : PixelFormat::PIXELFORMAT_BGRA8;
        }
        /// The drawable's format: BGRA8, or RGBA16F under HDR.
        [[nodiscard]] MTL::PixelFormat backBufferPixelFormat() const { return _backBufferPixelFormat; }
        void setAtmosphereUniforms(const void* data, size_t size) override;

        [[nodiscard]] MTL::Device* raw() const { return _device; }
        [[nodiscard]] MTL::CommandQueue* commandQueue() const { return _commandQueue; }
        [[nodiscard]] CA::MetalDrawable* frameDrawable() const { return _frameDrawable; }

        /**
         * The one command buffer all device work encodes into, in issue order (AGENTS.md, the
         * open command buffer). Created on demand; null while an encoder is open. Never commit
         * it yourself: call flushCommands(). A buffer committed on its own from commandQueue()
         * runs AHEAD of this one, so anything reading the frame's results flushes first.
         */
        [[nodiscard]] MTL::CommandBuffer* openCommandBuffer();

        /// Commits the open command buffer, so later buffers are ordered behind it. False, with
        /// nothing committed, while an encoder is open.
        bool flushCommands();

        std::shared_ptr<Shader> createShader(const ShaderDefinition& definition,
            const std::string& sourceCode = "") override;
        std::shared_ptr<Shader> createShaderFromCode(const ShaderDefinition& definition,
            const ShaderCode& code) override;

        std::unique_ptr<gpu::HardwareTexture> createGPUTexture(Texture* texture) override;

        std::shared_ptr<VertexBuffer> createVertexBuffer(const std::shared_ptr<VertexFormat>& format,
            int numVertices, const VertexBufferOptions& options = VertexBufferOptions{}) override;

        /// A VertexBuffer adopting an existing MTL::Buffer (zero-copy).
        std::shared_ptr<VertexBuffer> createVertexBufferFromMTLBuffer(
            const std::shared_ptr<VertexFormat>& format,
            int numVertices, MTL::Buffer* externalBuffer);

        std::shared_ptr<VertexBuffer> createVertexBufferFromNativeBuffer(
            const std::shared_ptr<VertexFormat>& format,
            int numVertices, void* nativeBuffer) override;


        bool supportsDualSourceBlending() const override { return true; }
        bool supportsIndependentBlending() const override { return true; }
        bool supportsTemporalUpscaler() const override;
        std::unique_ptr<TemporalUpscaler> createTemporalUpscaler(const TemporalUpscalerDesc& desc) override;
        bool beginGpuCapture(const std::string& path) override;
        void endGpuCapture() override;

        /// ASTC on the Apple GPU families, BC where the device reports it.
        bool supportsCompressedFormat(PixelFormat format) const override;

        // Encodes into the open command buffer and never waits; outside a frame the scope's end
        // commits it.
        void beginOfflineWork() override;
        void endOfflineWork() override;
        [[nodiscard]] bool offlineWorkActive() const override { return _envBatchDepth > 0; }

        std::shared_ptr<IndexBuffer> createIndexBuffer(IndexFormat format, int numIndices,
            const std::vector<uint8_t>& data = {}) override;
        std::shared_ptr<RenderTarget> createRenderTarget(const RenderTargetOptions& options) override;
        bool supportsCompute() const override { return true; }
        // Apple GPUs read baseInstance from an indexed indirect command.
        bool supportsIndirectFirstInstance() const override { return true; }
        bool supportsComputeStorageLevels() const override { return true; }

        // The bindless table: one argument buffer per in-flight frame (bindlessTable.h).
        bool supportsBindlessTextures() const override;
        uint32_t bindlessTextureCapacity() const override { return kBindlessTableTextureCapacity; }
        uint32_t bindlessSamplerCapacity() const override { return kBindlessTableSamplerCapacity; }
        std::shared_ptr<BindlessTable> createBindlessTable(const BindlessTableDesc& desc) override;
        void setBindlessTable(BindlessTable* table) override;
        void computeDispatch(const std::vector<Compute*>& computes, const std::string& label = "") override;

        /// Copies a per-frame CPU-written shared buffer needs (the CPU runs this many frames ahead).
        int maxFramesInFlight() const override { return MetalUniformRingBuffer::kMaxInflightFrames; }
        UniformRingStats uniformRingStats() const override
        {
            return _uniformRing ? _uniformRing->stats() : UniformRingStats{};
        }
        UniformRingStats transformRingStats() const override
        {
            return _transformRing ? _transformRing->stats() : UniformRingStats{};
        }

        std::pair<int, int> size() const override;
        float devicePixelRatio() const override;
        std::pair<int, int> windowSizeInPoints() const override;

        void setDepthBias(float depthBias, float slopeScale, float clamp) override;

        void startRenderPass(RenderPass* renderPass) override;

        int precompilePendingCount() const override;
        int precompilePipelineRequests() const override;
        void waitPrecompileIdle() override;

        void endRenderPass(RenderPass* renderPass) override;

        void setResolution(int width, int height) override;
        void onVsyncChanged() override;
        void setViewport(float x, float y, float w, float h) override;
        void setScissor(int x, int y, int w, int h) override;

        /// Consumed by the next indirect draw.
        void setIndirectDrawBuffer(void* nativeBuffer) override;

        /// The matrix palette for the next draw (slot 6), shared per frame by contentVersion.
        void setDynamicBatchPalette(const void* data, size_t size, uint64_t contentVersion = 0) override;

        /// Morph deltas (vertex slot 9) and params (slot 10) for the next draw.
        void setMorphState(const std::shared_ptr<VertexBuffer>& deltaBuffer,
            const void* params, size_t paramsSize) override;

        /// Particle (slots 7/8, mesh 9, params 11) and splat (7/8, SH 12, params 11) buffers for
        /// the next draw.
        using GraphicsDevice::setParticleState;
        void setParticleState(const std::shared_ptr<VertexBuffer>& particles,
            const std::shared_ptr<VertexBuffer>& order, const std::shared_ptr<VertexBuffer>& meshVertices,
            const void* params, size_t paramsSize) override;
        void setGSplatState(const std::shared_ptr<VertexBuffer>& splats,
            const std::shared_ptr<VertexBuffer>& order, const std::shared_ptr<VertexBuffer>& sh,
            const void* params, size_t paramsSize) override;

        /// Copies a cluster grid into a buffer pair of its own for this frame and binds it.
        void setClusterBuffers(const void* lightData, size_t lightSize,
            const void* cellData, size_t cellSize) override;

        void setClusterGridParams(const float* boundsMin, const float* boundsRange,
            const float* cellsCountByBoundsSize,
            int cellsX, int cellsY, int cellsZ, int maxLightsPerCell,
            int numClusteredLights) override;

    protected:
        void addBackendResourceCounts(LiveResourceCounts& counts) const override;

    private:
        struct DepthStencilCacheKey
        {
            uint32_t frontState;
            uint32_t backState;
            bool depthTest;
            bool depthWrite;
            CompareFunction depthFunc;

            bool operator==(const DepthStencilCacheKey&) const = default;
        };

        struct DepthStencilCacheKeyHash
        {
            size_t operator()(const DepthStencilCacheKey& key) const noexcept;
        };

        void onFrameStart() override;
        void waitForNextFrame() override;
        void onFrameEnd() override;

        // Writes the finished drawable out as a PNG; blocks.
        void captureDrawable(CA::MetalDrawable* drawable);

        int submitVertexBuffer(const std::shared_ptr<VertexBuffer>& vertexBuffer, int slot);
        MTL::DepthStencilState* resolveDepthStencilState(const DepthState* depthState,
            StencilParameters* stencilFront, StencilParameters* stencilBack);

        // startRenderPass()'s stages that touch device state.

        /// The frame's drawable, acquired on its first back-buffer pass and reused by
        /// the rest; false when none could be had.
        bool acquirePassDrawable();
        /// The back buffer's depth-stencil at the drawable's size, and under MSAA its
        /// multisampled colour and the single-sample depth resolve.
        void ensureBackBufferTextures(int width, int height, MTL::PixelFormat colorFormat);
        /// Names the encoder and opens a debug group for frame captures and traces.
        void labelPassEncoder(RenderPass& renderPass);
        /// The state every new encoder starts from.
        void beginPassEncoderState(const RenderTarget* target);

        // draw()'s stages, in the order it runs them.

        struct IndexBinding
        {
            MTL::Buffer* buffer = nullptr;   // null for a non-indexed draw
            MTL::IndexType type = MTL::IndexTypeUInt16;
        };
        /// The bytes that go in the per-draw material slot.
        struct UniformBlock
        {
            const void* data = nullptr;
            size_t size = 0;
        };
        void onBeginPrecompilePass(RenderPass* renderPass) override;
        void onEndPrecompilePass() override;
        // A precompile pass's draw: requests the pipeline it would bind.
        void requestDrawPipeline(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer);
        // The bound per-instance buffer (an isInstancing() format at slot 2 or above), or null.
        const std::shared_ptr<VertexBuffer>* instancingVertexBuffer() const;
        /// Submits the vertex buffers and sets the pipeline; false when the draw must be skipped.
        bool bindDrawPipeline(MTL::RenderCommandEncoder* passEncoder, const Primitive& primitive,
            const std::shared_ptr<IndexBuffer>& indexBuffer);
        /// The native buffer and index type; nullopt when the draw must be skipped.
        std::optional<IndexBinding> resolveIndexBinding(const std::shared_ptr<IndexBuffer>& indexBuffer);
        void applyEncoderCullMode(MTL::RenderCommandEncoder* passEncoder);
        /// Binds the material's textures when they changed and returns its uniform block.
        UniformBlock selectMaterialUniforms(const Material* boundMaterial);
        void bindMapLanes(MTL::RenderCommandEncoder* passEncoder);
        /// A quad pass's inputs, or the scene-wide textures (shadows, env, cookies ...).
        void bindPassTextures(MTL::RenderCommandEncoder* passEncoder);
        void updateReflectionUniforms();
        void submitDrawUniforms(MTL::RenderCommandEncoder* passEncoder, const Material* boundMaterial,
            const UniformBlock& uniforms);
        void bindDrawSampler(MTL::RenderCommandEncoder* passEncoder);
        void applyDepthStencilState(MTL::RenderCommandEncoder* passEncoder);
        /// The one-shot palette, morph, particle and splat bindings, consumed here.
        void bindPendingDrawResources(MTL::RenderCommandEncoder* passEncoder);
        void encodeDraw(MTL::RenderCommandEncoder* passEncoder, const Primitive& primitive,
            const IndexBinding& index, int numInstances, int indirectSlot);
        /// Everything a draw binds before it is encoded; nullopt when the draw must be skipped.
        std::optional<IndexBinding> prepareDraw(const Primitive& primitive,
            const std::shared_ptr<IndexBuffer>& indexBuffer, bool first);
        /// The counts a draw adds: frame statistics and the open buffer's early-commit totals.
        void finishDraw(const Primitive& primitive, int numInstances);

        // Returned by reference for an empty vertex buffer slot.
        static inline const std::shared_ptr<VertexBuffer> _nullVertexBuffer{nullptr};

        SDL_Window* _window;

        MTL::Device* _device;
        bool _ownsDevice = false;
        bool _gpuCaptureActive = false;   // beginGpuCapture started a capture endGpuCapture ends
        MTL::CommandQueue* _commandQueue;

        CA::MetalLayer* _metalLayer;
        MTL::PixelFormat _backBufferPixelFormat = MTL::PixelFormatBGRA8Unorm;

        union {
            MTL::RenderCommandEncoder* _renderPassEncoder;
            MTL::ComputeCommandEncoder* _computePassEncoder;
        };

        CA::MetalDrawable* _currentDrawable = nullptr;
        MTL::CommandBuffer* _commandBuffer = nullptr;

        // Shared by every back-buffer pass of the frame: nextDrawable() returns a new one each call.
        CA::MetalDrawable* _frameDrawable = nullptr;
        // Taken by waitForNextFrame; the drawable is retained until onFrameStart adopts it.
        bool _frameSlotTaken = false;
        CA::MetalDrawable* _preparedDrawable = nullptr;

        // What the current render encoder holds; draw() is their only writer and issues only
        // what differs (AGENTS.md). Reset with each new encoder (resetEncoderStateCache).
        MTL::RenderPipelineState* _pipelineState = nullptr;   // non-owning, see draw()
        MTL::Buffer* _encoderVertexBuffer0 = nullptr;
        MTL::Buffer* _encoderInstancingBuffer = nullptr;
        MTL::DepthStencilState* _encoderDepthStencilState = nullptr;
        int _encoderCullMode = -1;
        bool _encoderStencilReferenceValid = false;
        uint32_t _encoderStencilReferenceFront = 0;
        uint32_t _encoderStencilReferenceBack = 0;
        void resetEncoderStateCache();

        MTL::Buffer* _indirectDrawBuffer = nullptr;  // consumed by draw()


        // Nesting depth of beginOfflineWork/endOfflineWork.
        int _envBatchDepth = 0;
        // The first draw of the current sequence was skipped (prepareDraw).
        bool _skippingDrawSequence = false;

        struct Readback
        {
            MTL::Texture* texture = nullptr;   // retained until encoded
            gpu::TextureReadRegion region;
            uint32_t bytesPerPixel = 0;
            gpu::TextureReadCallback callback;
            MTL::Buffer* buffer = nullptr;     // shared staging, once encoded
            std::shared_ptr<std::atomic<bool>> done;
        };
        void encodeReadbacks(MTL::CommandBuffer* commandBuffer);
        void deliverReadbacks();
        void dropReadbacks();
        std::vector<Readback> _readbacksQueued;
        std::vector<Readback> _readbacksInFlight;

        // openCommandBuffer(): retained while open, released when committed.
        MTL::CommandBuffer* _openCommandBuffer = nullptr;
        // Outside a frame nothing commits the open buffer by itself, so scopes ending there flush.
        bool _insideFrame = false;
        // Set by the first onFrameStart; nothing reads it.
        bool _frameEverStarted = false;
        // What the open buffer holds, for the early commit after a heavy pass.
        uint32_t _openBufferDraws = 0;
        uint64_t _openBufferVertices = 0;

        // Palette ring offset for slot 6; consumed (SIZE_MAX) by draw().
        size_t _pendingPaletteOffset = SIZE_MAX;

        // Morph state, consumed by draw().
        MTL::Buffer* _pendingMorphDeltaBuffer = nullptr;
        std::array<uint8_t, 128> _pendingMorphParams{};
        size_t _pendingMorphParamsSize = 0;

        // Null when unsupported; also held by the base class.
        std::shared_ptr<gpu::MetalGpuProfiler> _metalGpuProfiler;

        // The bindless table. A table from setBindlessTable (a test's) overrides the engine's
        // own: one argument buffer per in-flight frame, rewritten from the registry at frame
        // start and before a draw when the registry moved. An index with no texture holds the
        // white 1x1; samplers live as long as the device.
        BindlessTable* _bindlessTable = nullptr;
        const void* _encoderBindlessKey = nullptr;
        uint64_t _encoderBindlessResidentVersion = 0;
        uint64_t _bindlessResidentVersion = 1;                 // moves with _bindlessResident
        std::array<MTL::Buffer*, MetalUniformRingBuffer::kMaxInflightFrames> _bindlessFrameBuffers{};
        std::array<uint64_t, MetalUniformRingBuffer::kMaxInflightFrames> _bindlessSlotVersion{};
        uint64_t _bindlessIdsVersion = 0;
        bool _bindlessCommittedThisFrame = false;
        size_t _bindlessFrameSlot = 0;
        std::vector<MTL::ResourceID> _bindlessIds;              // samplers, textures, arrays, volumes
        struct BindlessKindState
        {
            std::vector<uint64_t> versions;                     // per index
            std::vector<MTL::Texture*> textures;                // per index (borrowed)
            std::vector<BindlessResidency::Entry> snapshot;
        };
        std::array<BindlessKindState, static_cast<size_t>(BindlessKind::Count)> _bindlessKinds;
        // The draw's map lanes last set on the open encoder (GraphicsDevice::drawMapLanes).
        uint64_t _encoderLanesVersion = 0;
        std::vector<TextureSamplerState> _bindlessSamplerStates;
        uint64_t _bindlessGeneration = 0;
        uint64_t _bindlessSamplerGeneration = 0;
        std::vector<MTL::SamplerState*> _bindlessSamplers;      // owned
        std::vector<MTL::Resource*> _bindlessResident;          // the live textures
        MTL::Texture* _bindlessWhite = nullptr;                 // owned
        void clearPendingDrawResources();
        void syncBindlessTable();
        void releaseBindlessTable();
        void bindBindlessTable(MTL::RenderCommandEncoder* passEncoder);

        // Gaussian splat state, consumed by draw().
        MTL::Buffer* _pendingGSplatShBuffer = nullptr;
        MTL::Buffer* _pendingGSplatBuffer = nullptr;
        MTL::Buffer* _pendingGSplatOrderBuffer = nullptr;
        std::array<uint8_t, kGSplatParamsCapacity> _pendingGSplatParams{};
        size_t _pendingGSplatParamsSize = 0;

        // Particle state, consumed by draw().
        MTL::Buffer* _pendingParticleBuffer = nullptr;
        MTL::Buffer* _pendingParticleOrderBuffer = nullptr;
        MTL::Buffer* _pendingParticleMeshBuffer = nullptr;
        std::array<uint8_t, sizeof(GpuParticleRenderParams)> _pendingParticleParams{};
        size_t _pendingParticleParamsSize = 0;
        // Sampler states keyed on a texture's own wrap and filter; owns _defaultSampler.
        MetalSamplerCache _samplerCache;
        // Repeat, trilinear, anisotropic: slot 0 of every non-quad draw.
        MTL::SamplerState* _defaultSampler = nullptr;
        // Clamp, linear-mip, no anisotropy: quad passes (a repeating sampler wraps at the edges).
        MTL::SamplerState* _postSampler = nullptr;
        // Quad draws also get these at sampler slots 1 and 2 (see bindDrawSampler).
        MTL::SamplerState* _quadPointSampler = nullptr;
        MTL::SamplerState* _quadCompareSampler = nullptr;
        MTL::DepthStencilState* _defaultDepthStencilState = nullptr;
        MTL::DepthStencilState* _noWriteDepthStencilState = nullptr;
        MTL::DepthStencilState* _noTestDepthStencilState = nullptr;
        MTL::DepthStencilState* _noTestNoWriteDepthStencilState = nullptr;
        std::unordered_map<DepthStencilCacheKey, MTL::DepthStencilState*,
            DepthStencilCacheKeyHash> _stencilStateCache;
        // Multisampled with the back buffer. _backBufferDepthResolve is what a copy of the back
        // buffer's depth reads, a blit being unable to read a multisampled texture.
        MTL::Texture* _backBufferDepthTexture = nullptr;
        MTL::Texture* _backBufferMsaaColor = nullptr;
        MTL::Texture* _backBufferDepthResolve = nullptr;
        int _backBufferDepthWidth = 0;
        int _backBufferDepthHeight = 0;

        std::unique_ptr<MetalRenderPipeline> _renderPipeline;

        // The bound target's attachment-format key, resolved once per pass. Reset in
        // startRenderPass so a new target at a freed one's address cannot match.
        const RenderTarget* _psoFormatKeyTarget = nullptr;
        uint32_t _psoFormatKey = 0;
        bool _psoFormatKeyValid = false;

        /// Attachment-format key of the currently bound render target (0 = back buffer).
        uint32_t renderTargetFormatKey();
        std::unique_ptr<MetalComputePipeline> _computePipeline;

        std::vector<std::shared_ptr<MetalBindGroupFormat>> _bindGroupFormats;

        // Paces the CPU against the GPU; the rings below, and the cluster buffer sets,
        // rely on it. Declared before them, which hold a reference to it.
        MetalFrameGate _frameGate;

        // Per-draw uniform rings, growing inside a frame (AGENTS.md).
        std::unique_ptr<MetalUniformRingBuffer> _transformRing;  // ModelData (slot 2)
        bool _encoderDebugGroupOpen = false;   // pass-name debug group on the render encoder
        std::unique_ptr<MetalUniformRingBuffer> _uniformRing;    // MaterialUniforms (slot 3) + LightingUniforms (slot 4)
        std::unique_ptr<MetalPaletteRingBuffer> _paletteRing;   // matrix palette (slot 6)

        MetalUniformBinder _uniformBinder;

        MetalTextureBinder _textureBinder;

        // LTC area-light lookup textures (slots 20/21), owned by the renderer.
        Texture* _areaLightLut1 = nullptr;
        Texture* _areaLightLut2 = nullptr;
        Texture* _clusterShadowAtlas = nullptr;
        Texture* _userShaderTexture = nullptr;     // UserShaderData::texture (slot 46)
        Texture* _clusterCookieAtlas = nullptr;   // clustered cookie atlas (slot 36)

        // Attachment size of the open render pass, which the scissor is clamped to.
        int _passWidth = 0;
        int _passHeight = 0;
        // Without a depth attachment Metal rejects a draw whose depth-stencil state enables
        // anything, so every draw of such a pass takes the no-test, no-write state.
        bool _passHasDepth = true;

        // Each grid a frame binds gets its own CPU-written pair, reused only when that frame's
        // slot comes round (AGENTS.md, frames in flight). The two pointers are the bound pair.
        struct ClusterBufferSet
        {
            MTL::Buffer* light = nullptr;
            MTL::Buffer* cell = nullptr;
            size_t lightCapacity = 0;
            size_t cellCapacity = 0;
        };
        std::array<std::vector<ClusterBufferSet>, MetalUniformRingBuffer::kMaxInflightFrames> _clusterBufferSets;
        size_t _clusterFrameSlot = 0;
        size_t _clusterSetsUsed = 0;
        const void* _clusterLastLightData = nullptr;
        const void* _clusterLastCellData = nullptr;
        MTL::Buffer* _clusterLightBuffer = nullptr;
        MTL::Buffer* _clusterCellBuffer = nullptr;
        bool _clusterBuffersSet = false;
        // Zero-filled stand-ins bound when no grid is (a clustered variant declares both buffers).
        MTL::Buffer* _clusterEmptyLightBuffer = nullptr;
        MTL::Buffer* _clusterEmptyCellBuffer = nullptr;
        void bindClusterBuffersOnEncoder();
        size_t clusterBufferVram() const;

        // Drained every frame, or metal-cpp's autoreleased objects accumulate without bound.
        NS::AutoreleasePool* _framePool = nullptr;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Vulkan implementation of the graphics device.
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <algorithm>
#include <array>
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <SDL3/SDL.h>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "platform/graphics/shaderDiskCache.h"
#include "platform/graphics/gpu.h"
#include "platform/graphics/bindlessTable.h"
#include "platform/graphics/bindlessResidency.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/shaderBindings.h"
#include "vulkanGpuProfiler.h"
#include "vulkanUniformLayouts.h"
#include "vulkanUtils.h"

namespace visutwin::canvas::gpu
{
    class VulkanTexture;
}

namespace visutwin::canvas
{
    class VulkanRenderPipeline;
    struct VulkanPipelineDesc;
    class VulkanRenderTarget;
    class VulkanShader;
    class VulkanUniformRingBuffer;

    class VulkanGraphicsDevice : public GraphicsDevice
    {
    public:
        explicit VulkanGraphicsDevice(const GraphicsDeviceOptions& options);
        ~VulkanGraphicsDevice() override;

        // ── Core rendering ───────────────────────────────────────────────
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
        void setEnvironmentUniforms(Texture* envAtlas, float skyboxIntensity, float skyboxMip,
            const Vector3& skyDomeCenter = Vector3(0,0,0), bool isDome = false,
            Texture* skyboxCubeMap = nullptr) override;
        void setSkyboxRotation(const Quaternion& rotation) override;
        void setDitherJitter(const Vector4& jitter) override;
        void setUserShaderData(const UserShaderData& data) override;
        void setProbeVolumeData(const ProbeVolumeBlock& block) override;
        void setReflectionProbeUniforms(Texture* cubemap, const Vector3& boxMin,
            const Vector3& boxMax, bool boxProjection, float intensity,
            float maxLod) override;

        // SSR linearizes the sampled scene depth from the camera clip planes.
        void setCameraClipPlanes(float nearClip, float farClip) override
        {
            _lightingUbo.cameraNearFar[0] = nearClip;
            _lightingUbo.cameraNearFar[1] = farClip;
            _lightingNeedsUpload = true;
        }

        // Area-light LTC tables (set 3 bindings 8/9), borrowed: the renderer keeps them alive.
        void setAreaLightLuts(Texture* lut1, Texture* lut2) override
        {
            _areaLightLut1 = lut1;
            _areaLightLut2 = lut2;
        }

        // The clustered shadow atlas (set 3 binding 14), borrowed from LightTextureAtlas.
        void setClusterShadowAtlas(Texture* atlas) override
        {
            _clusterShadowAtlas = atlas;
        }
        void setClusterCookieAtlas(Texture* atlas) override
        {
            _clusterCookieAtlas = atlas;
        }

        /// Nishita atmosphere parameters (96-byte AtmosphereUniforms block).
        void setAtmosphereUniforms(const void* data, size_t size) override;

        /// One compiled variant covers every mode; the mode rides the lighting block.
        void setDebugShaderPass(const uint32_t mode) override
        {
            if (_lightingUbo.flagsAndPad[1] != mode) {
                _lightingUbo.flagsAndPad[1] = mode;
                _lightingNeedsUpload = true;
            }
        }

        // ── Shader creation ──────────────────────────────────────────────
        std::shared_ptr<Shader> createShader(const ShaderDefinition& definition,
            const std::string& sourceCode = "") override;
        std::shared_ptr<Shader> createShaderFromCode(const ShaderDefinition& definition,
            const ShaderCode& code) override;
        [[nodiscard]] const ShaderDiskCache* shaderDiskCache() const override
        {
            return _shaderDiskCache.enabled() ? &_shaderDiskCache : nullptr;
        }

        // ── Resource creation ────────────────────────────────────────────
        std::unique_ptr<gpu::HardwareTexture> createGPUTexture(Texture* texture) override;
        std::shared_ptr<VertexBuffer> createVertexBuffer(const std::shared_ptr<VertexFormat>& format,
            int numVertices, const VertexBufferOptions& options = VertexBufferOptions{}) override;
        std::shared_ptr<VertexBuffer> createVertexBufferFromNativeBuffer(
            const std::shared_ptr<VertexFormat>& format,
            int numVertices, void* nativeBuffer) override;
        std::shared_ptr<IndexBuffer> createIndexBuffer(IndexFormat format, int numIndices,
            const std::vector<uint8_t>& data = {}) override;
        std::shared_ptr<RenderTarget> createRenderTarget(const RenderTargetOptions& options) override;

        // ── Render pass lifecycle ────────────────────────────────────────
        void startRenderPass(RenderPass* renderPass) override;

        int precompilePendingCount() const override;
        int precompilePipelineRequests() const override;
        void waitPrecompileIdle() override;
        void endRenderPass(RenderPass* renderPass) override;

        // ── Dynamic state ────────────────────────────────────────────────
        // Applied to the live command buffer inside a pass, otherwise at the next pass start.
        void setViewport(float x, float y, float w, float h) override;
        void setScissor(int x, int y, int w, int h) override;
        void setDepthBias(float depthBias, float slopeScale, float clamp) override;
        void setDynamicBatchPalette(const void* data, size_t size, uint64_t contentVersion = 0) override;
        void setIndirectDrawBuffer(void* nativeBuffer) override {
            _indirectDrawBuffer = reinterpret_cast<VkBuffer>(nativeBuffer);
        }
        void setMorphState(const std::shared_ptr<VertexBuffer>& deltaBuffer,
            const void* params, size_t paramsSize) override;
        using GraphicsDevice::setParticleState;
        void setParticleState(const std::shared_ptr<VertexBuffer>& particles,
            const std::shared_ptr<VertexBuffer>& order, const std::shared_ptr<VertexBuffer>& meshVertices,
            const void* params, size_t paramsSize) override;
        void setGSplatState(const std::shared_ptr<VertexBuffer>& splats,
            const std::shared_ptr<VertexBuffer>& order,
            const std::shared_ptr<VertexBuffer>& sh,
            const void* params, size_t paramsSize) override;
        void setClusterBuffers(const void* lightData, size_t lightSize,
            const void* cellData, size_t cellSize) override;
        void setClusterGridParams(const float* boundsMin, const float* boundsRange,
            const float* cellsCountByBoundsSize, int cellsX, int cellsY, int cellsZ,
            int maxLightsPerCell, int numClusteredLights) override;

        // ── Display management ───────────────────────────────────────────
        void setResolution(int width, int height) override;
        void onVsyncChanged() override;
        /// The swapchain's present mode: FIFO under vsync, otherwise IMMEDIATE or MAILBOX where the
        /// surface offers one (FIFO where it offers neither).
        [[nodiscard]] VkPresentModeKHR presentMode() const { return _presentMode; }
        std::pair<int, int> size() const override;
        float devicePixelRatio() const override;
        /// The extent the swapchain should have for the surface's capabilities (maxPixelRatio).
        VkExtent2D targetSwapchainExtent(const VkSurfaceCapabilitiesKHR& caps) const;
        /// Whether that extent differs from the swapchain's.
        bool swapchainExtentStale() const;
        std::pair<int, int> windowSizeInPoints() const override;

        // False for a frame skipped at acquire: every pass of it is a no-op.
        bool frameRenderable() const override { return _frameActive; }

        // How far the frame loop runs ahead; uploads are queue-ordered, so callers need not respect it.
        int maxFramesInFlight() const override { return static_cast<int>(kMaxFramesInFlight); }
        UniformRingStats uniformRingStats() const override;

        // ── Vulkan accessors (for internal use by Vulkan subsystems) ─────
        [[nodiscard]] VkDevice device() const { return _device; }
        [[nodiscard]] VkPhysicalDevice physicalDevice() const { return _physicalDevice; }

        /// Every pipeline of this device is created through it (see createShaderCaches); a null
        /// handle when it could not be created, which pipeline creation accepts.
        [[nodiscard]] VkPipelineCache pipelineCache() const { return _pipelineCache; }
        /// Whoever creates a pipeline through pipelineCache() says so, so the cache is
        /// written back once the creations stop.
        void notePipelineCreated()
        {
            ++_pipelinesCreated;
            _framesSincePipelineCreated = 0;
        }
        [[nodiscard]] VkQueue graphicsQueue() const { return _graphicsQueue; }
        [[nodiscard]] uint32_t graphicsQueueFamily() const { return _graphicsQueueFamily; }
        [[nodiscard]] VkQueue presentQueue() const { return _presentQueue; }
        [[nodiscard]] uint32_t presentQueueFamily() const { return _presentQueueFamily; }
        [[nodiscard]] VmaAllocator vmaAllocator() const { return _vmaAllocator; }
        [[nodiscard]] VkFormat swapchainFormat() const { return _swapchainFormat; }
        [[nodiscard]] VkInstance instance() const { return _instance; }
        [[nodiscard]] uint32_t swapchainImageCount() const
        {
            return static_cast<uint32_t>(_swapchainImages.size());
        }

        /**
         * Opens a pass on this frame's swapchain image, its contents LOADED, for an overlay drawn
         * from "postrender" by code outside the engine; keeps `_swapchainImageLayout` current for
         * frameEnd. False when no frame records or no image is acquired, and endOverlayRendering
         * must then not be called.
         */
        bool beginOverlayRendering();
        void endOverlayRendering();

        // The frame's buffer, or an open offline scope's one-shot buffer. Everything that records
        // goes through here.
        [[nodiscard]] VkCommandBuffer currentCommandBuffer() const
        {
            return _offlineCommandBuffer != VK_NULL_HANDLE
                ? _offlineCommandBuffer : _frames[_frameIndex].commandBuffer;
        }

        // True while either a frame or an offline command buffer is recording.
        [[nodiscard]] bool recording() const
        {
            return _frameActive || _offlineCommandBuffer != VK_NULL_HANDLE;
        }

        void beginOfflineWork() override;
        void endOfflineWork() override;
        [[nodiscard]] bool offlineWorkActive() const override { return _offlineDepth > 0; }

        /**
         * Records into a one-shot command buffer, submits it and WAITS. Not while a frame or offline
         * scope records: it would run ahead of the unsubmitted work. False when not submitted.
         */
        bool runOneShotCommands(const std::function<void(VkCommandBuffer)>& record);
        [[nodiscard]] VkFormat depthFormat() const { return _depthFormat; }
        /// Every aspect of the swapchain depth image: a depth-stencil image's layout
        /// transitions must name both.
        [[nodiscard]] VkImageAspectFlags depthImageAspect() const
        {
            return vulkanFormatHasStencil(_depthFormat)
                ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_DEPTH_BIT;
        }
        [[nodiscard]] bool validationEnabled() const { return _validationEnabled; }
        [[nodiscard]] std::shared_ptr<const std::atomic_uint32_t> validationErrorCounter() const {
            return _validationErrorCount;
        }
        // Diagnostics for tests and telemetry, describing the recording frame slot.
        [[nodiscard]] size_t currentFrameDescriptorPoolCount() const {
            return _frames[_frameIndex].descriptorPools.size();
        }
        [[nodiscard]] size_t currentFrameCachedImageDescriptorSetCount() const {
            return _frames[_frameIndex].imageDescriptorCache.size();
        }

        // Records resource uploads into a shared batch. flushUploads submits
        // without waiting; retirement callbacks run after its fence signals.
        void enqueueUpload(std::function<void(VkCommandBuffer)> record,
            std::function<void()> retire = {});
        void flushUploads();

        // Destroys once every frame that could reference the resource has completed. Resource
        // destructors must use it: an in-flight frame may still read the resource.
        void deferDestroy(std::function<void()> destroyFn);

        /// The format's compression feature AND optimal-tiling sampled support: image creation
        /// fails rather than degrades.
        [[nodiscard]] bool supportsCompressedFormat(PixelFormat format) const override;

        /// Whether a render target may render into one depth slice of a volume texture.
        [[nodiscard]] bool supportsVolumeSliceRendering() const { return _volumeSliceRendering; }
        /// Whether a 3D blit's source z must be given in units of the destination level's depth.
        [[nodiscard]] bool volumeBlitSourceZByDestinationDepth() const { return _volumeBlitSourceZByDestinationDepth; }

        [[nodiscard]] bool supportsDualSourceBlending() const override
        {
            return _dualSrcBlendEnabled;
        }

        [[nodiscard]] bool supportsMultiDrawIndirect() const override { return _multiDrawIndirectEnabled; }
        // drawIndirectFirstInstance is enabled with multiDrawIndirect.
        [[nodiscard]] bool supportsIndirectFirstInstance() const override { return _multiDrawIndirectEnabled; }
        // An RG32F storage image needs the extended storage formats.
        [[nodiscard]] bool supportsComputeStorageLevels() const override { return _storageImageExtendedFormats; }
        // MoltenVK keeps a compute encoder apart from the render encoders after it, barriers or not.
        [[nodiscard]] bool computeSerializesWithRenderPasses() const override { return _moltenVk; }
        [[nodiscard]] bool supportsIndependentBlending() const override
        {
            return _independentBlendEnabled;
        }

        // Custom shader source is GLSL, compiled through shaderc; MSL is refused.
        [[nodiscard]] ShaderLanguage shaderLanguage() const override
        {
            return ShaderLanguage::Glsl;
        }

        // Expires with the device. A resource that can outlive it (static caches at exit) locks
        // this before touching VkDevice and skips its frees once it has expired.
        [[nodiscard]] std::weak_ptr<bool> aliveToken() const { return _aliveToken; }


        void copyRenderTarget(RenderTarget* source, Texture* colorDestination,
            Texture* depthDestination) override;
        void generateMipmaps(Texture* texture) override;

        /// Depth-stencil when the swapchain depth has a stencil (UI masks): a depth grab copies
        /// into this, and vkCmdCopyImage needs matching formats.
        PixelFormat backBufferDepthFormat() const override
        {
            return vulkanFormatHasStencil(_depthFormat) ? PixelFormat::PIXELFORMAT_DEPTHSTENCIL
                                                        : PixelFormat::PIXELFORMAT_DEPTH;
        }
        PixelFormat backBufferColorFormat() const override
        {
            if (_swapchainFormat == VK_FORMAT_R16G16B16A16_SFLOAT) {
                return PixelFormat::PIXELFORMAT_RGBA16F;
            }
            return _swapchainFormat == VK_FORMAT_R8G8B8A8_UNORM
                ? PixelFormat::PIXELFORMAT_RGBA8 : PixelFormat::PIXELFORMAT_BGRA8;
        }
        bool supportsCompute() const override { return true; }

        // The bindless table (bindlessTable.h): an update-after-bind, partially bound set.
        bool supportsBindlessTextures() const override { return _descriptorIndexing; }
        uint32_t bindlessTextureCapacity() const override { return _descriptorIndexing ? kBindlessTableTextureCapacity : 0; }
        uint32_t bindlessSamplerCapacity() const override { return _descriptorIndexing ? kBindlessTableSamplerCapacity : 0; }
        std::shared_ptr<BindlessTable> createBindlessTable(const BindlessTableDesc& desc) override;
        void setBindlessTable(BindlessTable* table) override;
        void computeDispatch(const std::vector<Compute*>& computes,
            const std::string& label = "") override;

    protected:
        void addBackendResourceCounts(LiveResourceCounts& counts) const override;

    private:
        void onFrameStart() override;
        void waitForNextFrame() override;
        void onFrameEnd() override;

        // Back-buffer capture: recordScreenshotCopy copies the swapchain image into a host-visible
        // buffer (leaving it in TRANSFER_SRC); writeScreenshotFromBuffer reads it once the fence signals.
        void recordScreenshotCopy(VkCommandBuffer cmd, VkBuffer& outBuffer,
            VmaAllocation& outAllocation);
        void writeScreenshotFromBuffer(VmaAllocation allocation);

    public:
        // Texture::readAsync: recorded at frame end, delivered at a frame start after that slot's
        // fence. A texture going away cancels its queued reads.
        void queueReadback(gpu::VulkanTexture* texture, const gpu::TextureReadRegion& region,
            gpu::TextureReadCallback callback);
        void cancelReadbacks(const gpu::VulkanTexture* texture);

    private:
        struct Readback
        {
            gpu::VulkanTexture* texture = nullptr;   // until recorded
            gpu::TextureReadRegion region;
            gpu::TextureReadCallback callback;
            VkBuffer buffer = VK_NULL_HANDLE;
            VmaAllocation allocation = nullptr;
            void* mapped = nullptr;
            size_t size = 0;
            uint32_t frameIndex = 0;
        };
        void recordReadbacks(VkCommandBuffer cmd);
        void deliverReadbacks();
        void dropReadbacks(std::vector<Readback>& readbacks);
        std::vector<Readback> _readbacksQueued;
        std::vector<Readback> _readbacksRecorded;   // in this frame's command buffer, not yet submitted
        std::vector<Readback> _readbacksInFlight;

        void initialize(const GraphicsDeviceOptions& options);
        // Only when initialize() throws: no destructor runs for a failed constructor, so every
        // handle acquired is released here.
        void cleanupPartialInitialization() noexcept;

        void initInstance(SDL_Window* window, const GraphicsDeviceOptions& options);
        void initDevice(const GraphicsDeviceOptions& options);
        // initialize()'s stages after the device exists, in order; each throws on failure.
        void createAllocator();
        void createUploadCommandPool();
        void createSamplers();
        void createFallbackImages();
        /// A 1×1 white RGBA8 image with `layers` layers (6: a cubemap), its view and its upload.
        void createWhiteImage(uint32_t layers, VkImage& image, VmaAllocation& allocation,
            VkImageView& view, const char* name);
        /// The per-draw uniform ring and the persistent material and lighting sets naming it.
        void createUniformRing();
        [[nodiscard]] VkPresentModeKHR choosePresentMode() const;
        [[nodiscard]] bool initSwapchain(
            int width, int height,
            VkSwapchainKHR oldSwapchain = VK_NULL_HANDLE);
        void cleanupSwapchain();
        void createDepthResources();
        void destroyDepthResources();
        void createPerFrameResources();
        void destroyPerFrameResources();

        // Destroys the constructor's samplers, idempotently. The ONE release path for both the
        // destructor and cleanupPartialInitialization().
        void destroySamplers() noexcept;
        void destroyFallbackImages() noexcept;
        [[nodiscard]] bool createSwapchainSemaphores();
        void destroySwapchainSemaphores();

        // Deferred is NOT a success: the window has no usable size yet, the rebuild stays pending
        // and no frame renders until one succeeds.
        enum class SwapchainRecreation { Recreated, Deferred, Failed };

        // Rebuilds against oldSwapchain without idling the device; old resources are retired
        // behind the frame fences.
        [[nodiscard]] SwapchainRecreation recreateSwapchain();

        // Throttled warning, so a device stuck in Deferred reports itself.
        void reportSwapchainDeferred();
        void collectRetiredSwapchains(bool force);

        // A failed submit leaves its fence unsignaled and its acquire semaphore unconsumed:
        // consume the semaphore with an empty wait, then rebuild the swapchain.
        void recoverFailedFrameSubmission(VkResult result);

        // Runs the deferred destroys whose frames have completed, or all of them when `force`
        // (the device must be idle).
        void flushDeferredDestroys(bool force);
        void collectUploads(bool wait);
        void destroyComputeResources();

        // Records the viewport, scissor and depth bias into the live pass.
        void applyViewport();
        void applyScissor();
        void applyDepthBias();
        [[nodiscard]] VkDescriptorPool createFrameDescriptorPool(uint32_t maxSets);
        [[nodiscard]] VkDescriptorSet allocateFrameDescriptorSet(
            VkDescriptorSetLayout layout);
        [[nodiscard]] VkDescriptorSet getOrCreateImageDescriptorSet(
            VkDescriptorSetLayout layout,
            std::span<const VkDescriptorImageInfo> imageInfos);
        /**
         * Reallocates the uniform ring when the previous frame asked for more than it holds, behind
         * a device idle, and rewrites the two descriptor sets naming it.
         */
        void growUniformRingIfNeeded();

        /// A pool with the material and lighting sets, written to the ring's buffer. Replaces
        /// _persistentDescriptorPool and the two sets; the caller keeps or destroys the old pool.
        void createUniformRingDescriptorSets();

        /// Mid-frame: the ring moves to a larger buffer (VulkanUniformRingBuffer::spill) and the
        /// draws that follow bind new sets naming it. False when either could not be made.
        bool spillUniformRing(VkDeviceSize minBytes);
        void destroyRetiredUniformRingPools();

        /// Points the persistent material and lighting sets at the ring's current buffer; also
        /// used at initialization, so the two cannot drift.
        void writeUniformRingDescriptors();

        [[nodiscard]] std::optional<uint32_t> allocateUniform(
            const void* data, VkDeviceSize size);

        // startRenderPass()'s stages.

        /// The dynamic-rendering attachments one pass begins with.
        struct PassAttachments
        {
            std::vector<VkRenderingAttachmentInfo> colors;
            VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            VkRenderingAttachmentInfo stencil{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            bool hasDepth = false;
            bool hasStencil = false;
            VkExtent2D extent{};
            // The attachments' sample count, which a pipeline drawn in the pass must match.
            VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        };
        void prepareOffscreenColorAttachments(VkCommandBuffer cmd, VulkanRenderTarget& target,
            const RenderPass* renderPass, PassAttachments& out);
        void prepareOffscreenDepthAttachment(VkCommandBuffer cmd, VulkanRenderTarget& target,
            const RenderPass* renderPass, PassAttachments& out);
        void prepareSwapchainAttachments(VkCommandBuffer cmd, const RenderPass* renderPass, PassAttachments& out);
        /// Marks the pass active and gives it a full-target viewport and scissor.
        void beginPassState(VulkanRenderTarget* offscreen, const PassAttachments& attachments);

        // draw()'s stages, in order. A bind* stage returns false when the draw must be skipped.

        /// The one-shot geometry bindings a draw consumes, moved out of the device before any
        /// fallible work so an aborted draw cannot leak them into the next.
        struct DrawResources
        {
            std::optional<uint32_t> paletteOffset;
            VkDeviceSize paletteSize = 0;
            std::shared_ptr<VertexBuffer> morphDeltaBuffer;
            std::optional<uint32_t> morphParamsOffset;
            VkDeviceSize morphParamsSize = 0;
            std::shared_ptr<VertexBuffer> particleBuffer;
            std::shared_ptr<VertexBuffer> particleOrderBuffer;
            std::shared_ptr<VertexBuffer> particleMeshBuffer;
            std::array<uint8_t, sizeof(GpuParticleRenderParams)> particleParams{};
            size_t particleParamsSize = 0;
            std::shared_ptr<VertexBuffer> splatBuffer;
            std::shared_ptr<VertexBuffer> splatOrderBuffer;
            std::shared_ptr<VertexBuffer> splatShBuffer;
            std::array<uint8_t, kGSplatParamsCapacity> splatParams{};
            size_t splatParamsSize = 0;
        };
        DrawResources takePendingDrawResources();
        void onBeginPrecompilePass(RenderPass* renderPass) override;
        void onEndPrecompilePass() override;
        // A precompile pass's draw: requests the pipeline it would bind, built on a compile thread.
        void requestDrawPipeline(const Primitive& primitive);
        // What a draw's pipeline is keyed on besides the bound state: the instance format and the
        // pass's attachment formats and sample count.
        struct DrawPipelineTarget
        {
            std::shared_ptr<VertexFormat> instanceFormat;
            std::array<VkFormat, 8> colorFormats{};
            size_t colorFormatCount = 0;
            VkFormat depthFormat = VK_FORMAT_UNDEFINED;
            VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        };
        DrawPipelineTarget drawPipelineTarget() const;
        // One description for get() and request(), so a precompiled pipeline is the one the draw
        // looks up. Views `target`'s colour formats.
        VulkanPipelineDesc drawPipelineDesc(const Primitive& primitive, VulkanShader* shader,
            const DrawPipelineTarget& target) const;
        /// Binds the pipeline for the bound state and the vertex and instance buffers.
        [[nodiscard]] bool bindDrawPipeline(VkCommandBuffer cmd, const Primitive& primitive,
            const std::shared_ptr<VulkanShader>& shader);
        void applyStencilReference(VkCommandBuffer cmd);
        void flushPushConstants(VkCommandBuffer cmd);
        void syncHdrPassFlag();
        [[nodiscard]] bool bindLightingSet(VkCommandBuffer cmd);           // set 2
        [[nodiscard]] bool bindMaterialUniformSet(VkCommandBuffer cmd);    // set 0
        [[nodiscard]] bool bindMaterialTextureSet(VkCommandBuffer cmd);    // set 1
        [[nodiscard]] bool bindSceneTextureSet(VkCommandBuffer cmd);       // set 3
        [[nodiscard]] bool bindGeometrySet(VkCommandBuffer cmd, const VulkanShader& shader,
            const DrawResources& resources);                               // set 4
        [[nodiscard]] bool bindClusterSet(VkCommandBuffer cmd);            // set 5
        [[nodiscard]] bool bindGpuDrivenSet(VkCommandBuffer cmd,
            const DrawResources& resources);                               // set 6
        void issueDraw(VkCommandBuffer cmd, const Primitive& primitive,
            const std::shared_ptr<IndexBuffer>& indexBuffer, int numInstances, int indirectSlot);
        /// Everything a draw does before it is issued: the pipeline when `first`, stencil, push
        /// constants and descriptor sets 0-7. The command buffer, or null to skip the draw.
        VkCommandBuffer prepareDraw(const Primitive& primitive, bool first);
        /// Binds `indexBuffer` unless it is already bound; false when it has no buffer.
        bool bindDrawIndexBuffer(VkCommandBuffer cmd, const std::shared_ptr<IndexBuffer>& indexBuffer);

        // multiDraw's argument records: a host-visible buffer per frame slot, rewound at frame start
        // and grown within a frame by retiring the full buffer.
        struct MultiDrawArgs
        {
            VkBuffer buffer = VK_NULL_HANDLE;
            VmaAllocation allocation = nullptr;
            uint8_t* mapped = nullptr;
            VkDeviceSize capacity = 0;
            VkDeviceSize used = 0;
        };
        std::vector<MultiDrawArgs> _multiDrawArgs;
        bool allocateMultiDrawArgs(VkDeviceSize bytes, VkBuffer& buffer, VkDeviceSize& offset, uint8_t*& mapped);
        void destroyMultiDrawArgs();

        // Set-1 contents: the fallbacks, then the material's textures, then a quad pass's inputs.
        void writeDefaultMaterialTextureInfos(std::span<VkDescriptorImageInfo> imageInfos) const;
        void writeQuadTextureInfos(std::span<VkDescriptorImageInfo> imageInfos) const;
        /// A set-3 view for a sampler2D slot, or white when the texture has none.
        [[nodiscard]] VkImageView sceneTextureView(Texture* texture) const;
        /// A set-3 view for a samplerCube slot, or the white cubemap.
        [[nodiscard]] VkImageView sceneCubeView(Texture* texture) const;
        /// True when the texture is a colour attachment of the pass being recorded.
        [[nodiscard]] bool isActiveColorAttachment(Texture* texture) const;

        SDL_Window* _window = nullptr;
        bool _validationEnabled = false;
        std::shared_ptr<std::atomic_uint32_t> _validationErrorCount =
            std::make_shared<std::atomic_uint32_t>(0);

        // ── Vulkan core objects ──────────────────────────────────────────
        VkInstance _instance = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT _debugMessenger = VK_NULL_HANDLE;
        VkSurfaceKHR _surface = VK_NULL_HANDLE;
        VkPhysicalDevice _physicalDevice = VK_NULL_HANDLE;
        VkDevice _device = VK_NULL_HANDLE;
        VkQueue _graphicsQueue = VK_NULL_HANDLE;
        uint32_t _graphicsQueueFamily = 0;
        VkQueue _presentQueue = VK_NULL_HANDLE;
        uint32_t _presentQueueFamily = 0;

        // ── Memory allocator ─────────────────────────────────────────────
        VmaAllocator _vmaAllocator = VK_NULL_HANDLE;

        // ── Swapchain ────────────────────────────────────────────────────
        VkSwapchainKHR _swapchain = VK_NULL_HANDLE;
        VkFormat _swapchainFormat = VK_FORMAT_UNDEFINED;
        VkPresentModeKHR _presentMode = VK_PRESENT_MODE_FIFO_KHR;
        // DisplayFormat::HDR asked for, and the instance has the extended colour spaces.
        bool _hdrRequested = false;
        bool _swapchainColorspaceExtension = false;
        // Non-null while offline (out-of-frame) work is recording.
        VkCommandBuffer _offlineCommandBuffer = VK_NULL_HANDLE;
        int _offlineDepth = 0;
        // The first draw of the current sequence was skipped (prepareDraw).
        bool _skippingDrawSequence = false;
        VkExtent2D _swapchainExtent = {0, 0};
        std::vector<VkImage> _swapchainImages;
        std::vector<VkImageView> _swapchainImageViews;
        bool _swapchainRecreationPending = false;
        // Frames lost to a deferred rebuild; throttles reportSwapchainDeferred.
        uint64_t _swapchainDeferredFrames = 0;

        // A device-owned image with its allocation, view and tracked layout (the antialiased back
        // buffer's colour and depth-stencil).
        struct OwnedImage
        {
            VkImage image = VK_NULL_HANDLE;
            VmaAllocation allocation = VK_NULL_HANDLE;
            VkImageView view = VK_NULL_HANDLE;
            VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        };
        void createOwnedImage(OwnedImage& out, VkFormat format, VkSampleCountFlagBits samples,
            VkImageUsageFlags usage, VkImageAspectFlags aspect, const char* what);
        void destroyOwnedImage(OwnedImage& image);

        struct RetiredSwapchain
        {
            uint64_t frame = 0;
            VkSwapchainKHR swapchain = VK_NULL_HANDLE;
            std::vector<VkImageView> imageViews;
            VkImage depthImage = VK_NULL_HANDLE;
            VmaAllocation depthAllocation = VK_NULL_HANDLE;
            VkImageView depthImageView = VK_NULL_HANDLE;
            OwnedImage msaaColor;
            OwnedImage msaaDepth;
            std::vector<VkSemaphore> renderFinishedSemaphores;
        };
        std::deque<RetiredSwapchain> _retiredSwapchains;

        // ── Depth buffer ─────────────────────────────────────────────────
        VkImage _depthImage = VK_NULL_HANDLE;
        // Tracked like _swapchainImageLayout, so LOAD_OP_LOAD passes keep its contents.
        VkImageLayout _depthImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocation _depthAllocation = VK_NULL_HANDLE;
        VkImageView _depthImageView = VK_NULL_HANDLE;
        VkFormat _depthFormat = VK_FORMAT_D32_SFLOAT;

        // ── Per-frame resources (double-buffered) ────────────────────────
        static constexpr uint32_t kMaxFramesInFlight = 2;

        static constexpr uint32_t kInitialDescriptorSets = 256;
        // The widest image set. A set wider than this is not created and its draws are skipped
        // silently, so it is derived from the binding table, never a literal.
        static constexpr uint32_t kMaxCachedImageBindings = std::max<uint32_t>(
            kSceneTextureBindingCount, static_cast<uint32_t>(kMaterialTextureBindings.size()));

        struct ImageDescriptorKey {
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            uint32_t count = 0;
            std::array<VkSampler, kMaxCachedImageBindings> samplers{};
            std::array<VkImageView, kMaxCachedImageBindings> views{};

            bool operator==(const ImageDescriptorKey&) const = default;
        };

        struct ImageDescriptorKeyHash {
            size_t operator()(const ImageDescriptorKey& key) const;
        };

        // The last set handed out per layout with the exact image infos asked for: consecutive draws
        // nearly always repeat it, answered by one memcmp. `serial` ties it to _frameSerial.
        struct LastImageDescriptorSet {
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            uint64_t serial = 0;
            uint32_t count = 0;
            std::array<VkDescriptorImageInfo, kMaxCachedImageBindings> infos{};
            VkDescriptorSet set = VK_NULL_HANDLE;
        };
        std::array<LastImageDescriptorSet, 2> _lastImageDescriptorSets{};
        size_t _lastImageDescriptorSetVictim = 0;

        struct FrameDescriptorPool {
            VkDescriptorPool handle = VK_NULL_HANDLE;
            uint32_t maxSets = 0;
        };

        struct PerFrame {
            VkCommandPool   commandPool    = VK_NULL_HANDLE;
            VkCommandBuffer commandBuffer  = VK_NULL_HANDLE;
            VkSemaphore     imageAvailable = VK_NULL_HANDLE;
            VkFence         inFlightFence  = VK_NULL_HANDLE;
            std::vector<FrameDescriptorPool> descriptorPools;
            size_t activeDescriptorPool = 0;
            std::unordered_map<ImageDescriptorKey, VkDescriptorSet,
                ImageDescriptorKeyHash> imageDescriptorCache;
        };
        std::array<PerFrame, kMaxFramesInFlight> _frames{};
        uint32_t _frameIndex = 0;
        uint32_t _swapchainImageIndex = 0;

        // Between a successful acquire and the submit. A frame whose acquire fails is skipped:
        // nothing records, submits or presents.
        bool _frameActive = false;

        // The device can no longer submit safely: frameStart / frameEnd become no-ops rather than
        // wait on a fence that cannot signal.
        bool _renderingDisabled = false;

        // Fault injection, reached only through the validation smoke test's friend accessor.
        std::optional<VkResult> _submitResultOverride;
        static std::atomic_int _initializationFailureCheckpoint;
        friend struct VulkanGraphicsDeviceTestAccess;

        // Monotonic count of submitted frames — stamps deferred destroys.
        uint64_t _frameNumber = 0;

        struct DeferredDestroy
        {
            uint64_t frame = 0;
            std::function<void()> fn;
        };
        // Resources whose owners died while frames may still read them, drained after the fence
        // wait (flushDeferredDestroys).
        std::mutex _deferredDestroyMutex;
        std::deque<DeferredDestroy> _deferredDestroys;

        // One per swapchain IMAGE, not per frame in flight: the next acquire's image is unknown, so
        // a per-frame semaphore could collide with a pending present.
        std::vector<VkSemaphore> _renderFinishedSemaphores;

        // The acquired image's layout, UNDEFINED at frame start: onFrameEnd transitions to PRESENT
        // from it, which must hold for a frame that never reached startRenderPass too.
        VkImageLayout _swapchainImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        // ── Upload resources (batched asynchronous staging transfers) ─────
        // Ends, submits, waits on and frees a one-shot buffer from _uploadCommandPool.
        bool submitAndWait(VkCommandBuffer commandBuffer);

        VkCommandPool _uploadCommandPool = VK_NULL_HANDLE;

        struct PendingUpload
        {
            std::function<void(VkCommandBuffer)> record;
            std::function<void()> retire;
        };
        struct InFlightUpload
        {
            VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
            VkFence fence = VK_NULL_HANDLE;
            std::vector<std::function<void()>> retirements;
        };
        std::mutex _uploadMutex;
        std::vector<PendingUpload> _pendingUploads;
        std::deque<InFlightUpload> _inFlightUploads;

        struct ComputePipelineResources {
            VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
            VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
            VkPipeline pipeline = VK_NULL_HANDLE;
            std::vector<VkDescriptorType> descriptorTypes;
            // Built with set 1 for the scene maps (compute.h); its layout is the device's.
            bool sceneMaps = false;
            VkDescriptorSetLayout sceneMapsSetLayout = VK_NULL_HANDLE;
        };
        std::unordered_map<int, ComputePipelineResources> _computePipelines;

        // computeDispatch()'s stages.
        /// Resolves the compute's bindings, then builds, writes and queues one dispatch.
        bool enqueueComputeDispatch(Compute& compute);   // false when nothing was enqueued
        /// The cached pipeline for this shader, built on first use for these descriptor
        /// types; null when it cannot be built or the shader was built for other types.
        const ComputePipelineResources* computePipelineFor(const VulkanShader& shader,
            const std::vector<VkDescriptorType>& types, bool sceneMaps, const std::string& computeName);
        /// Set 1 of a compute with scene maps: its block, pool and set, written from what
        /// Compute::prepareDispatch resolved; false (nothing left allocated) on failure.
        bool writeComputeSceneMaps(Compute& compute, VkDescriptorSetLayout setLayout, VkDescriptorPool& pool,
            VkDescriptorSet& set, VkBuffer& buffer, VmaAllocation& allocation);
        // The one set-1 layout every compute with scene maps shares, made on first use.
        VkDescriptorSetLayout _computeSceneMapsSetLayout = VK_NULL_HANDLE;
        /// A mapped uniform buffer holding `data`; false when it cannot be allocated.
        bool createComputeUniformBuffer(const std::vector<uint8_t>& data, VkBuffer& buffer,
            VmaAllocation& allocation);

        std::shared_ptr<VertexBuffer> _pendingParticleBuffer;
        std::shared_ptr<VertexBuffer> _pendingParticleOrderBuffer;
        std::shared_ptr<VertexBuffer> _pendingParticleMeshBuffer;
        std::array<uint8_t, sizeof(GpuParticleRenderParams)> _pendingParticleParams{};
        size_t _pendingParticleParamsSize = 0;
        std::shared_ptr<VertexBuffer> _pendingGSplatBuffer;
        std::shared_ptr<VertexBuffer> _pendingGSplatOrderBuffer;
        std::shared_ptr<VertexBuffer> _pendingGSplatShBuffer;
        std::array<uint8_t, kGSplatParamsCapacity> _pendingGSplatParams{};
        size_t _pendingGSplatParamsSize = 0;

        // ── Shaders kept between runs ────────────────────────────────────
        // The pipeline cache is written back once pipeline creation has stopped for a while, and when
        // the device goes away (a killed process never reaches that).
        void createShaderCaches(const GraphicsDeviceOptions& options);
        void savePipelineCache();
        void savePipelineCacheWhenSettled();
        void destroyShaderCaches();
        ShaderDiskCache _shaderDiskCache;
        VkPipelineCache _pipelineCache = VK_NULL_HANDLE;
        std::string _pipelineCacheKey;
        // The payload size of the cache file, so a run that only hit cached pipelines writes nothing.
        uint64_t _pipelineCacheOnDiskSize = 0;
        uint64_t _pipelinesCreated = 0;
        uint64_t _pipelinesSaved = 0;
        int _framesSincePipelineCreated = 0;

        // ── Render pipeline ──────────────────────────────────────────────
        std::unique_ptr<VulkanRenderPipeline> _renderPipeline;
        VkPipeline _currentPipeline = VK_NULL_HANDLE;
        bool _dynamicRenderingActive = false;

        // The offscreen target of the open pass, whose attachments go back to SHADER_READ_ONLY at
        // endRenderPass.
        VulkanRenderTarget* _activeOffscreenTarget = nullptr;
        // The open pass's sample count (PassAttachments::samples); 1 for the overlay.
        VkSampleCountFlagBits _activeRasterSamples = VK_SAMPLE_COUNT_1_BIT;
        // The antialiased back buffer: passes draw into these and resolve into the swapchain image
        // and _depthImage. Sized and retired with the swapchain.
        OwnedImage _msaaColor;
        OwnedImage _msaaDepth;

        // The open pass's extent: the viewport and scissor fall back to it at zero size.
        VkExtent2D _activeExtent{0, 0};

        // A depth-only offscreen pass (shadow map): binds white in place of the shadow maps.
        bool _depthOnlyPass = false;

        // Recorded at pass start and on every setDepthBias (VK_DYNAMIC_STATE_DEPTH_BIAS).
        float _depthBiasConstant = 0.0f;
        float _depthBiasSlope = 0.0f;
        float _depthBiasClamp = 0.0f;

        // ── Push constants ───────────────────────────────────────────────
        struct PushConstants {
            float viewProjection[16]{};
            float model[16]{};
        };
        PushConstants _pushConstants{};
        bool _pushConstantsDirty = false;
        VkBuffer _indirectDrawBuffer = VK_NULL_HANDLE;

        // ── Default resources ────────────────────────────────────────────
        VkSampler _defaultSampler = VK_NULL_HANDLE;
        // The separate material images' sampler (linear, repeat), as Metal's displacement
        // sampler.
        VkSampler _materialExtraSampler = VK_NULL_HANDLE;
        // A QUAD draw's separate images read through this: Metal's post sampler (linear, clamp).
        VkSampler _quadExtraSampler = VK_NULL_HANDLE;
        VkImage _whiteImage = VK_NULL_HANDLE;
        VmaAllocation _whiteAllocation = VK_NULL_HANDLE;
        VkImageView _whiteImageView = VK_NULL_HANDLE;

        // ── Per-draw / per-pass uniform plumbing ─────────────────────────
        // Feeds the dynamic material (set 0) and lighting (set 2) sets; only the offsets change.
        std::unique_ptr<VulkanUniformRingBuffer> _uniformRing;
        VkDescriptorPool _persistentDescriptorPool = VK_NULL_HANDLE;
        // Pools whose sets the spilling frame's earlier draws bound; freed behind a device idle.
        std::vector<VkDescriptorPool> _retiredUniformRingPools;
        VkDescriptorSet _materialDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet _lightingDescriptorSet = VK_NULL_HANDLE;
        VkDeviceSize _uboOffsetAlignment = 256;

        // One draw's geometry state: palette and params copied into the ring when set; the morph
        // delta buffer is retained until the draw consumes it.
        std::optional<uint32_t> _pendingPaletteOffset;
        VkDeviceSize _pendingPaletteSize = 0;
        std::shared_ptr<VertexBuffer> _pendingMorphDeltaBuffer;
        std::optional<uint32_t> _pendingMorphParamsOffset;
        VkDeviceSize _pendingMorphParamsSize = 0;
        std::optional<uint32_t> _clusterLightOffset;
        VkDeviceSize _clusterLightSize = 0;
        std::optional<uint32_t> _clusterCellOffset;
        VkDeviceSize _clusterCellSize = 0;

        // Uploaded once a frame, or when setLightingUniforms changes it.
        VulkanLightingUBO _lightingUbo{};
        bool _lightingNeedsUpload = true;

        // Once-a-frame throttle for allocation failures; pool exhaustion moves to a larger pool.
        bool _descriptorAllocationErrorWarned = false;
        bool _uniformOverflowReportedThisFrame = false;

        // Per-draw reuse within ONE frame (ring and pools are frame-scoped); `_frameSerial` moves on
        // at every frame start and invalidates it all.
        uint64_t _frameSerial = 0;
        struct MaterialUniformSlot
        {
            uint64_t version = 0;
            uint32_t offset = 0;
            uint64_t frame = ~0ull;
        };
        // Every material packed this frame, current while its `frame` is _frameSerial. Not cleared
        // per frame (a node per material); pruned only when it grows far past a frame's writes.
        std::unordered_map<const void*, MaterialUniformSlot> _materialUniformSlots;
        size_t _materialUniformSlotsWritten = 0;

        // What the recording command buffer has bound, so a draw issues only what differs. draw()
        // is the ONLY writer on the graphics bind point; anything else binding a set, a vertex or
        // index buffer or the stencil reference goes through it or calls resetBoundDrawState().
        struct BoundDrawState
        {
            struct Set
            {
                VkDescriptorSet set = VK_NULL_HANDLE;
                std::array<uint32_t, 2> dynamicOffsets{};
                uint32_t dynamicOffsetCount = 0;
            };
            std::array<Set, 8> sets{};
            VkBuffer vertexBuffer = VK_NULL_HANDLE;
            VkBuffer instanceBuffer = VK_NULL_HANDLE;
            VkBuffer indexBuffer = VK_NULL_HANDLE;
            VkIndexType indexType = VK_INDEX_TYPE_MAX_ENUM;
            bool stencilReferenceSet = false;
            uint32_t stencilReferenceFront = 0;
            uint32_t stencilReferenceBack = 0;

            // Set 0: the reuse key and version of the bound material block; null for a block nothing
            // may repeat.
            const void* uniformKey = nullptr;
            uint64_t uniformVersion = 0;

            // Set 1: the material, its uniformsVersion (texture setters move it too) and the instance
            // lightmap the bound set was built from; a draw repeating them reuses the set.
            bool textureSetKnown = false;
            const Material* textureMaterial = nullptr;
            uint64_t textureMaterialVersion = 0;
            VkDescriptorSet textureSet = VK_NULL_HANDLE;
        } _bound;
        void resetBoundDrawState();
        /// Binds the bindless table at kBindlessTableVulkanSet, if there is one.
        void bindBindlessSet(VkCommandBuffer cmd);
        // Binds `set` at `index` unless it is bound there; `dynamicOffset` null for no dynamic buffer.
        void bindSetIfChanged(VkCommandBuffer cmd, uint32_t index, VkDescriptorSet set,
            const uint32_t* dynamicOffsets, uint32_t dynamicOffsetCount);
        void bindSetIfChanged(VkCommandBuffer cmd, uint32_t index, VkDescriptorSet set,
            const uint32_t* dynamicOffset = nullptr);
        struct ClusterSetReuse
        {
            uint32_t lightOffset = 0;
            uint32_t cellOffset = 0;
            VkDeviceSize lightSize = 0;
            VkDeviceSize cellSize = 0;
            uint64_t frame = ~0ull;
            VkDescriptorSet set = VK_NULL_HANDLE;
        } _clusterSetReuse;
        uint64_t _clusterSentinelFrame = ~0ull;
        std::optional<uint32_t> _clusterSentinelLightOffset;
        std::optional<uint32_t> _clusterSentinelCellOffset;

        // A device FEATURE before any sampler may ask for anisotropy; the ratio is the base
        // class's maxAnisotropy().
        bool _samplerAnisotropyEnabled = false;
        // multiDrawIndirect and drawIndirectFirstInstance, enabled together: multiDraw's one call.
        bool _multiDrawIndirectEnabled = false;
        bool _storageImageExtendedFormats = false;
        bool _dualSrcBlendEnabled = false;
        // Descriptor indexing with update-after-bind and partially bound images, and an eighth set
        // to spare: the bindless table is available.
        bool _descriptorIndexing = false;
        BindlessTable* _bindlessTable = nullptr;
        // One update-after-bind set per frame slot, writing only entries whose registry version
        // moved (bindlessResidency.h): at frame start and before a draw when the registry moved.
        struct BindlessFrameTable
        {
            VkDescriptorSet set = VK_NULL_HANDLE;
            std::array<std::vector<uint64_t>, static_cast<size_t>(BindlessKind::Count)> synced;
            uint64_t samplerGeneration = 0;
            uint64_t textureGeneration = 0;
            size_t samplersWritten = 0;
        };
        std::array<BindlessFrameTable, kMaxFramesInFlight> _bindlessFrames{};
        VkDescriptorPool _bindlessFramePool = VK_NULL_HANDLE;
        std::vector<VkSampler> _bindlessSamplers;
        std::vector<TextureSamplerState> _bindlessSamplerStates;
        std::vector<VkWriteDescriptorSet> _bindlessWrites;
        std::vector<VkDescriptorImageInfo> _bindlessImageInfos;
        std::array<std::vector<BindlessResidency::Entry>, static_cast<size_t>(BindlessKind::Count)> _bindlessSnapshots;
        uint64_t _bindlessGeneration = 0;
        // The draw's lanes block in the ring, by GraphicsDevice::drawMapLanesVersion(), for this frame.
        struct LanesSlot { uint32_t offset = 0; uint64_t frame = 0; };
        std::unordered_map<uint64_t, LanesSlot> _lanesUniformSlots;
        bool createBindlessFrameTables();
        void destroyBindlessFrameTables();
        void syncBindlessTable();
        VkSampler createBindlessSampler(const TextureSamplerState& state);
        bool _independentBlendEnabled = false;
        bool _textureCompressionAstcLdr = false;
        bool _textureCompressionBc = false;
        uint32_t _maxDualSrcDrawBuffers = 0;
        // A 2D view of one volume slice may be created (a portability-subset feature).
        bool _volumeSliceRendering = true;
        // MoltenVK places a 3D blit's source z by the DESTINATION level's depth; a volume's mip
        // blits then name their source z in destination units (held by tests/textureCopyTests.cpp).
        bool _volumeBlitSourceZByDestinationDepth = false;
        bool _moltenVk = false;

        // The resolve mode for multisampled depth, or NONE when the device offers none.
        VkResolveModeFlagBits _depthResolveMode = VK_RESOLVE_MODE_NONE;

        // Dies with the device — see aliveToken().
        std::shared_ptr<bool> _aliveToken = std::make_shared<bool>(true);

        // High-res skybox cubemap bound at set 3 binding 6 (white-cube fallback).
        Texture* _skyboxCubeTexture = nullptr;
        Texture* _reflectionProbeTexture = nullptr;

        // LTC area-light LUTs (set 3 bindings 8/9), read through _envSampler (linear, clamp).
        Texture* _areaLightLut1 = nullptr;
        Texture* _areaLightLut2 = nullptr;

        // Clustered spot-shadow depth array (set 3 binding 14).
        Texture* _clusterShadowAtlas = nullptr;
        Texture* _clusterCookieAtlas = nullptr;
        Texture* _userShaderTexture = nullptr;   // UserShaderData::texture, set 3 binding 24

        // The base class's _gpuProfiler, typed; null without timestamp support.
        std::shared_ptr<gpu::VulkanGpuProfiler> _vulkanGpuProfiler;

        uint32_t _lightingSlotOffset = 0;

        // The scene's environment atlas (set 3), borrowed; read through a clamp sampler so its
        // seam does not wrap.
        Texture* _envAtlasTexture = nullptr;
        VkSampler _envSampler = VK_NULL_HANDLE;

        // The directional shadow map (set 3), borrowed; read through a clamp sampler.
        Texture* _shadowMapTexture = nullptr;
        Texture* _shadowMapTexture1 = nullptr;   // directional shadow slot 1 (scene binding 22)
        VkSampler _shadowSampler = VK_NULL_HANDLE;

        // Local light shadows (set 3): two spot depth maps and two omni cubes, borrowed.
        Texture* _localShadowTexture0 = nullptr;
        Texture* _localShadowTexture1 = nullptr;
        bool _localShadowVsm0 = false;   // the slot holds a VSM spot's moments
        bool _localShadowVsm1 = false;
        Texture* _omniShadowCube0 = nullptr;
        Texture* _omniShadowCube1 = nullptr;

        // Light cookies (set 3): two spot and two omni cookies, borrowed.
        Texture* _cookieTexture2D0 = nullptr;
        Texture* _cookieTexture2D1 = nullptr;
        Texture* _cookieTextureCube0 = nullptr;
        Texture* _cookieTextureCube1 = nullptr;

        // 1×1 white cube for unbound omni shadow slots (a 2D view cannot back a samplerCube).
        VkImage _whiteCubeImage = VK_NULL_HANDLE;
        VmaAllocation _whiteCubeAllocation = VK_NULL_HANDLE;
        VkImageView _whiteCubeImageView = VK_NULL_HANDLE;

        int _width = 0;
        int _height = 0;
    };
}

#endif // VISUTWIN_HAS_VULKAN

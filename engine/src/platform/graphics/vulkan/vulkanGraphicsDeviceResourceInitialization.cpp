// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 27.07.2026
//

#ifdef VISUTWIN_HAS_VULKAN

#define VMA_IMPLEMENTATION
// The portability subset's feature struct (MoltenVK, KosmicKrisp) is a beta extension.
#define VK_ENABLE_BETA_EXTENSIONS
#include "vulkanGraphicsDevice.h"

#include <atomic>
#include <chrono>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include <VkBootstrap.h>
#include <SDL3/SDL_vulkan.h>

#include "vulkanIndexBuffer.h"
#include "vulkanRenderPipeline.h"
#include "vulkanRenderTarget.h"
#include "vulkanShader.h"
#include "vulkanShaderCompiler.h"
#include "vulkanTexture.h"
#include "vulkanUniformRingBuffer.h"
#include "vulkanUtils.h"
#include "vulkanVertexBuffer.h"

#include "core/scopedTimer.h"
#include "core/math/color.h"
#include "core/math/vector3.h"
#include "platform/graphics/compute.h"
#include "platform/graphics/renderPass.h"
#include "platform/graphics/shaderFeatures.h"
#include "platform/graphics/texture.h"
#include "scene/materials/material.h"
#include "spdlog/spdlog.h"


namespace visutwin::canvas
{

    namespace
    {
        bool looksLikeGlsl(const std::string& source)
        {
            const auto firstChar = source.find_first_not_of(" \t\r\n");
            return firstChar != std::string::npos &&
                source.compare(firstChar, 8, "#version") == 0;
        }

        VKAPI_ATTR VkBool32 VKAPI_CALL vulkanValidationCallback(
            const VkDebugUtilsMessageSeverityFlagBitsEXT severity,
            const VkDebugUtilsMessageTypeFlagsEXT,
            const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
            void* userData)
        {
            const char* message = callbackData && callbackData->pMessage
                ? callbackData->pMessage
                : "Vulkan validation emitted an empty message";

            // The bindless set exceeds maxPerSetDescriptors, and MoltenVK's layout-support query
            // counts against its non-argument-buffer limits, so it answers false for a set it
            // creates and reads correctly (bindlessTable.h; bindless-gpu reads the last entry).
            if (callbackData && callbackData->pMessageIdName &&
                std::strcmp(callbackData->pMessageIdName, "VUID-vkCreateDescriptorSetLayout-support-09582") == 0) {
                spdlog::debug("Vulkan validation (ignored, the bindless set): {}", message);
                return VK_FALSE;
            }

            if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
                if (userData) {
                    static_cast<std::atomic_uint32_t*>(userData)->fetch_add(
                        1, std::memory_order_relaxed);
                }
                spdlog::error("Vulkan validation: {}", message);
            } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
                spdlog::warn("Vulkan validation: {}", message);
            } else {
                spdlog::debug("Vulkan validation: {}", message);
            }
            return VK_FALSE;
        }
    }

    std::atomic_int
        VulkanGraphicsDevice::_initializationFailureCheckpoint{0};

    VulkanGraphicsDevice::VulkanGraphicsDevice(const GraphicsDeviceOptions& options)
    {
        try {
            initialize(options);
        } catch (...) {
            cleanupPartialInitialization();
            throw;
        }
    }

    namespace
    {
        struct SamplerDesc
        {
            VkFilter filter = VK_FILTER_LINEAR;
            VkSamplerMipmapMode mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            VkSamplerAddressMode addressMode = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            float maxLod = VK_LOD_CLAMP_NONE;
            VkBool32 anisotropyEnable = VK_FALSE;
            float maxAnisotropy = 0.0f;
        };

        /// One of the device's shared samplers; throws, naming it, when it cannot be made.
        VkSampler createDeviceSampler(VkDevice device, const SamplerDesc& desc, const char* name)
        {
            VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            info.magFilter = desc.filter;
            info.minFilter = desc.filter;
            info.mipmapMode = desc.mipmapMode;
            info.addressModeU = desc.addressMode;
            info.addressModeV = desc.addressMode;
            info.addressModeW = desc.addressMode;
            info.maxLod = desc.maxLod;
            info.anisotropyEnable = desc.anisotropyEnable;
            info.maxAnisotropy = desc.maxAnisotropy;
            VkSampler sampler = VK_NULL_HANDLE;
            if (vkCreateSampler(device, &info, nullptr, &sampler) != VK_SUCCESS) {
                throw std::runtime_error(
                    std::string("VulkanGraphicsDevice: ") + name + " sampler creation failed");
            }
            return sampler;
        }
    }

    void VulkanGraphicsDevice::initialize(
        const GraphicsDeviceOptions& options)
    {
        _window = options.window;
        _validationEnabled = options.enableValidation;
        _hdrRequested = options.displayFormat == DisplayFormat::HDR;
        initVsync(options.vsync);
        if (_window == nullptr) {
            throw std::invalid_argument(
                "VulkanGraphicsDevice: window must not be null");
        }

        int w = 0, h = 0;
        if (!SDL_GetWindowSizeInPixels(_window, &w, &h)) {
            throw std::runtime_error(
                std::string(
                    "VulkanGraphicsDevice: failed to query window size in pixels: ") +
                SDL_GetError());
        }
        _width = w;
        _height = h;

        initInstance(_window, options);
        if (_instance == VK_NULL_HANDLE || _surface == VK_NULL_HANDLE) {
            throw std::runtime_error(
                "VulkanGraphicsDevice: instance/surface initialization failed");
        }

        initDevice(options);
        if (_physicalDevice == VK_NULL_HANDLE ||
            _device == VK_NULL_HANDLE ||
            _graphicsQueue == VK_NULL_HANDLE ||
            _presentQueue == VK_NULL_HANDLE) {
            throw std::runtime_error(
                "VulkanGraphicsDevice: device/queue initialization failed");
        }

        createAllocator();
        createShaderCaches(options);
        spdlog::info("Vulkan back buffer: {}x MSAA", resolveBackBufferSamples(options.antialias));

        if (!initSwapchain(_width, _height)) {
            throw std::runtime_error("VulkanGraphicsDevice: swapchain creation failed");
        }
        createDepthResources();
        createPerFrameResources();
        if (_initializationFailureCheckpoint.exchange(
                0, std::memory_order_relaxed) != 0) {
            throw std::runtime_error(
                "VulkanGraphicsDevice: injected initialization failure");
        }

        createUploadCommandPool();
        _renderPipeline = std::make_unique<VulkanRenderPipeline>(this);
        if (_descriptorIndexing && !createBindlessFrameTables()) {
            spdlog::error("VulkanGraphicsDevice: the bindless frame tables could not be created");
        }
        createSamplers();
        createFallbackImages();
        createUniformRing();

        // Cheap to create (only query pools); null without timestamp bits, so gpuProfiler() answers
        // null as on a backend without profiling.
        _vulkanGpuProfiler = gpu::VulkanGpuProfiler::create(
            _device, _physicalDevice, _graphicsQueueFamily);
        _gpuProfiler = _vulkanGpuProfiler;

        spdlog::info("VulkanGraphicsDevice initialized ({}x{})", _width, _height);
    }

    void VulkanGraphicsDevice::createAllocator()
    {
        VmaAllocatorCreateInfo allocatorInfo{};
        allocatorInfo.physicalDevice = _physicalDevice;
        allocatorInfo.device = _device;
        allocatorInfo.instance = _instance;
        allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
        if (vmaCreateAllocator(
                &allocatorInfo, &_vmaAllocator) != VK_SUCCESS ||
            _vmaAllocator == VK_NULL_HANDLE) {
            throw std::runtime_error(
                "VulkanGraphicsDevice: VMA allocator creation failed");
        }
    }

    void VulkanGraphicsDevice::createUploadCommandPool()
    {
        // Batched, nonblocking staging transfers record into buffers from this pool.
        VkCommandPoolCreateInfo uploadPoolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        uploadPoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        uploadPoolInfo.queueFamilyIndex = _graphicsQueueFamily;
        if (vkCreateCommandPool(
                _device, &uploadPoolInfo, nullptr,
                &_uploadCommandPool) != VK_SUCCESS) {
            throw std::runtime_error(
                "VulkanGraphicsDevice: upload command pool creation failed");
        }
    }

    void VulkanGraphicsDevice::createSamplers()
    {
        // Every sampler created here must also be released by destroySamplers().

        // Default: linear, repeat, full mip chain.
        _defaultSampler = createDeviceSampler(_device, SamplerDesc{}, "default");

        // Clamp to edge so the equirect seam and the atlas sub-rects never wrap into each other; no
        // anisotropy, which smears the atan2 wrap.
        _envSampler = createDeviceSampler(_device,
            SamplerDesc{.addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE}, "environment");

        // The separate material images' sampler: linear, repeat AND the device's anisotropy, exactly
        // as the per-texture samplers, or every oblique surface diverges from Metal.
        _materialExtraSampler = createDeviceSampler(_device, SamplerDesc{
            .anisotropyEnable = maxAnisotropy() > 1.0f ? VK_TRUE : VK_FALSE,
            .maxAnisotropy = std::max(maxAnisotropy(), 1.0f),
        }, "material");

        // The same binding for a quad draw: Metal's post sampler (clamp, linear mips, no anisotropy),
        // so a quad input does not wrap at the screen edge.
        _quadExtraSampler = createDeviceSampler(_device,
            SamplerDesc{.addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE}, "quad");

        // Nearest, clamp, no mips, no comparison: the shader gathers and compares itself, and depth
        // formats often cannot be filtered linearly.
        _shadowSampler = createDeviceSampler(_device, SamplerDesc{
            .filter = VK_FILTER_NEAREST,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .maxLod = 0.0f,
        }, "shadow");
    }

    void VulkanGraphicsDevice::createFallbackImages()
    {
        // Every image created here must also be released by destroyFallbackImages().

        // 1×1 white texture: the fallback for unbound texture slots.
        createWhiteImage(1, _whiteImage, _whiteAllocation, _whiteImageView, "image");

        // The fallback for unbound omni shadow slots: cube-compatible to back a samplerCube, white so
        // an unshadowed omni light reads fully lit.
        createWhiteImage(6, _whiteCubeImage, _whiteCubeAllocation, _whiteCubeImageView, "cubemap");
    }

    void VulkanGraphicsDevice::createWhiteImage(const uint32_t layers, VkImage& image,
        VmaAllocation& allocation, VkImageView& view, const char* name)
    {
        const bool cube = layers == 6;
        const auto fail = [name](const char* what) {
            return std::runtime_error(
                std::string("VulkanGraphicsDevice: fallback ") + name + " " + what);
        };

        VkImageCreateInfo imgInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imgInfo.imageType = VK_IMAGE_TYPE_2D;
        imgInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
        imgInfo.extent = {1, 1, 1};
        imgInfo.mipLevels = 1;
        imgInfo.arrayLayers = layers;
        imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imgInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        imgInfo.flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;

        VmaAllocationCreateInfo aInfo{};
        aInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        if (vmaCreateImage(_vmaAllocator, &imgInfo, &aInfo, &image, &allocation, nullptr) != VK_SUCCESS) {
            throw fail("creation failed");
        }

        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = image;
        viewInfo.viewType = cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
        if (vkCreateImageView(_device, &viewInfo, nullptr, &view) != VK_SUCCESS) {
            throw fail("view creation failed");
        }

        // One white RGBA8 texel per layer.
        const std::vector<uint32_t> whitePixels(layers, 0xFFFFFFFFu);
        const VkDeviceSize stagingSize = whitePixels.size() * sizeof(uint32_t);
        VkBuffer stagingBuf = VK_NULL_HANDLE;
        VmaAllocation stagingAlloc = VK_NULL_HANDLE;
        VkBufferCreateInfo sInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        sInfo.size = stagingSize;
        sInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo saInfo{};
        saInfo.usage = VMA_MEMORY_USAGE_CPU_ONLY;
        if (vmaCreateBuffer(_vmaAllocator, &sInfo, &saInfo, &stagingBuf, &stagingAlloc, nullptr) != VK_SUCCESS) {
            throw fail("staging buffer creation failed");
        }
        void* mapped = nullptr;
        if (vmaMapMemory(_vmaAllocator, stagingAlloc, &mapped) != VK_SUCCESS) {
            vmaDestroyBuffer(_vmaAllocator, stagingBuf, stagingAlloc);
            throw fail("staging buffer mapping failed");
        }
        memcpy(mapped, whitePixels.data(), stagingSize);
        vmaUnmapMemory(_vmaAllocator, stagingAlloc);

        enqueueUpload([image, stagingBuf, layers](VkCommandBuffer cmd) {
            vulkanTransitionImageLayout(cmd, image,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers);
            // One copy per layer (a cubemap's faces are distinct array layers).
            std::vector<VkBufferImageCopy> regions(layers);
            for (uint32_t layer = 0; layer < layers; ++layer) {
                regions[layer].bufferOffset = layer * sizeof(uint32_t);
                regions[layer].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
                regions[layer].imageExtent = {1, 1, 1};
            }
            vkCmdCopyBufferToImage(cmd, stagingBuf, image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layers, regions.data());
            vulkanTransitionImageLayout(cmd, image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers);
        }, [allocator = _vmaAllocator, stagingBuf, stagingAlloc] {
            vmaDestroyBuffer(allocator, stagingBuf, stagingAlloc);
        });
    }

    void VulkanGraphicsDevice::createUniformRing()
    {
        // The per-draw uniform ring; slot sizes are aligned to the dynamic-UBO granularity.
        constexpr VkDeviceSize kRegionBytes = 8u * 1024u * 1024u;  // 8 MB / frame
        _uniformRing = std::make_unique<VulkanUniformRingBuffer>(
            _vmaAllocator, kMaxFramesInFlight, kRegionBytes, _uboOffsetAlignment,
            std::max<VkDeviceSize>(kPerDrawUniformCapacity, sizeof(VulkanLightingUBO)));
        createUniformRingDescriptorSets();
    }

    void VulkanGraphicsDevice::createUniformRingDescriptorSets()
    {
        // Never reset: the two sets name the ring's buffer and only their dynamic offsets
        // change per draw.
        std::array<VkDescriptorPoolSize, 1> sizes{};
        sizes[0] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3};   // the material block, its lanes, the lighting
        VkDescriptorPoolCreateInfo dpInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpInfo.maxSets = 2;
        dpInfo.poolSizeCount = static_cast<uint32_t>(sizes.size());
        dpInfo.pPoolSizes = sizes.data();
        if (vkCreateDescriptorPool(
                _device, &dpInfo, nullptr, &_persistentDescriptorPool) != VK_SUCCESS) {
            throw std::runtime_error(
                "VulkanGraphicsDevice: persistent descriptor pool creation failed");
        }

        // Allocation only: the buffer is written by writeUniformRingDescriptors, which also runs
        // when the ring grows, so the two paths cannot drift.
        auto allocSet = [&](VkDescriptorSetLayout layout) {
            VkDescriptorSet set = VK_NULL_HANDLE;
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            ai.descriptorPool = _persistentDescriptorPool;
            ai.descriptorSetCount = 1;
            ai.pSetLayouts = &layout;
            if (vkAllocateDescriptorSets(_device, &ai, &set) != VK_SUCCESS) {
                throw std::runtime_error(
                    "VulkanGraphicsDevice: persistent descriptor allocation failed");
            }
            return set;
        };

        // The range covers the largest block bound here: quad effects share the slot.
        static_assert(sizeof(MaterialUniforms) <= kPerDrawUniformCapacity);
        _materialDescriptorSet = allocSet(_renderPipeline->materialSetLayout());
        _lightingDescriptorSet = allocSet(_renderPipeline->lightingSetLayout());
        writeUniformRingDescriptors();
    }

    void VulkanGraphicsDevice::destroySamplers() noexcept
    {
        if (_device == VK_NULL_HANDLE) return;

        // Keep this list exhaustive: it is the ONLY place the constructor's samplers are released.
        for (VkSampler* sampler : {&_shadowSampler, &_envSampler,
                 &_materialExtraSampler, &_quadExtraSampler, &_defaultSampler}) {
            if (*sampler != VK_NULL_HANDLE) {
                vkDestroySampler(_device, *sampler, nullptr);
                *sampler = VK_NULL_HANDLE;
            }
        }
    }

    void VulkanGraphicsDevice::destroyFallbackImages() noexcept
    {
        // The ONLY place the constructor's fallback images are released, as destroySamplers().
        for (auto& [view, image, allocation] :
                {std::tie(_whiteImageView, _whiteImage, _whiteAllocation),
                 std::tie(_whiteCubeImageView, _whiteCubeImage, _whiteCubeAllocation)}) {
            if (_device != VK_NULL_HANDLE && view != VK_NULL_HANDLE) {
                vkDestroyImageView(_device, view, nullptr);
                view = VK_NULL_HANDLE;
            }
            if (_vmaAllocator != VK_NULL_HANDLE && image != VK_NULL_HANDLE) {
                vmaDestroyImage(_vmaAllocator, image, allocation);
                image = VK_NULL_HANDLE;
                allocation = VK_NULL_HANDLE;
            }
        }
    }

    void VulkanGraphicsDevice::createShaderCaches(const GraphicsDeviceOptions& options)
    {
        _shaderDiskCache = ShaderDiskCache(ShaderDiskCache::resolveDirectory(
            options.shaderCacheDirectory, options.persistentShaderCache));
        if (_shaderDiskCache.enabled()) {
            setVulkanShaderDiskCache(&_shaderDiskCache);
            // Once a process: stale entries are never asked for again, and a killed writer leaves its
            // temporary file.
            static std::atomic<bool> pruned{false};
            if (!pruned.exchange(true)) {
                const auto started = std::chrono::steady_clock::now();
                const auto result = _shaderDiskCache.prune();
                if (result.filesRemoved > 0) {
                    spdlog::info("Vulkan shader cache: pruned {} files ({:.1f} MB) in {:.1f} ms, {:.1f} MB kept",
                        result.filesRemoved, static_cast<double>(result.bytesRemoved) / 1e6,
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(),
                        static_cast<double>(result.bytesKept) / 1e6);
                }
            }
        }

        // The pipeline cache is per device, driver and APPLICATION: a VkPipelineCache only grows, and
        // MoltenVK compiles every library in it at creation. The driver also checks its own header.
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(_physicalDevice, &properties);
        const std::string application = options.pipelineCacheName.empty()
            ? ShaderDiskCache::executableName() : options.pipelineCacheName;
        _pipelineCacheKey = "vulkan pipeline cache\n";
        _pipelineCacheKey += "application " + application + "\n";
        _pipelineCacheKey += "vendor " + std::to_string(properties.vendorID) +
            " device " + std::to_string(properties.deviceID) +
            " driver " + std::to_string(properties.driverVersion) + "\nuuid";
        for (const uint8_t byte : properties.pipelineCacheUUID) {
            _pipelineCacheKey += " " + std::to_string(byte);
        }

        // Larger than this, loading costs more than rebuilding: start empty so the next save holds
        // only this run's pipelines.
        constexpr uint64_t kMaxPipelineCacheLoadBytes = 32ull << 20;
        std::optional<std::vector<uint8_t>> stored;
        if (const auto size = _shaderDiskCache.storedSize("pipelines", _pipelineCacheKey);
            size && *size > kMaxPipelineCacheLoadBytes) {
            spdlog::info("Vulkan shader cache: pipeline cache of {:.1f} MB is over {} MB; starting it afresh",
                static_cast<double>(*size) / 1e6, kMaxPipelineCacheLoadBytes >> 20);
        } else {
            stored = _shaderDiskCache.load("pipelines", _pipelineCacheKey);
        }
        VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        if (stored) {
            info.initialDataSize = stored->size();
            info.pInitialData = stored->data();
            _pipelineCacheOnDiskSize = stored->size();
        }
        if (vkCreatePipelineCache(_device, &info, nullptr, &_pipelineCache) != VK_SUCCESS) {
            // Data the driver refuses outright: try once more with none.
            info.initialDataSize = 0;
            info.pInitialData = nullptr;
            if (vkCreatePipelineCache(_device, &info, nullptr, &_pipelineCache) != VK_SUCCESS) {
                _pipelineCache = VK_NULL_HANDLE;
            }
        }
        if (_shaderDiskCache.enabled()) {
            spdlog::info("Vulkan shader cache: '{}' ({} bytes of pipeline cache loaded)",
                _shaderDiskCache.directory().string(), stored ? stored->size() : 0);
        }
    }

    void VulkanGraphicsDevice::savePipelineCache()
    {
        // What a precompile is still building goes into the cache with the rest.
        waitPrecompileIdle();
        _pipelinesSaved = _pipelinesCreated;
        if (_pipelineCache == VK_NULL_HANDLE || !_shaderDiskCache.enabled()) {
            return;
        }
        const auto started = std::chrono::steady_clock::now();
        size_t size = 0;
        if (vkGetPipelineCacheData(_device, _pipelineCache, &size, nullptr) != VK_SUCCESS || size == 0) {
            return;
        }
        std::vector<uint8_t> data(size);
        const VkResult result = vkGetPipelineCacheData(_device, _pipelineCache, &size, data.data());
        if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
            return;
        }
        data.resize(size);
        // A cache hit counts as a creation too. The cache only grows, so an unchanged size means no
        // new entry; compare sizes, not bytes (MoltenVK reorders the entries on each save).
        if (data.size() == _pipelineCacheOnDiskSize) {
            return;
        }
        if (_shaderDiskCache.store("pipelines", _pipelineCacheKey, data)) {
            _pipelineCacheOnDiskSize = data.size();
            spdlog::debug("Vulkan shader cache: wrote {} bytes of pipeline cache in {:.1f} ms", data.size(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        }
    }

    void VulkanGraphicsDevice::savePipelineCacheWhenSettled()
    {
        // Once per burst of new pipelines, a while after the last: serializing is not free, and a
        // loading scene would write it again and again.
        constexpr int kSettledFrames = 120;
        if (_pipelinesCreated != _pipelinesSaved && ++_framesSincePipelineCreated > kSettledFrames) {
            savePipelineCache();
        }
    }

    void VulkanGraphicsDevice::destroyShaderCaches()
    {
        if (_pipelinesCreated != _pipelinesSaved) {
            savePipelineCache();
        }
        if (_pipelineCache != VK_NULL_HANDLE) {
            vkDestroyPipelineCache(_device, _pipelineCache, nullptr);
            _pipelineCache = VK_NULL_HANDLE;
        }
        releaseVulkanShaderDiskCache(&_shaderDiskCache);
    }

    VulkanGraphicsDevice::~VulkanGraphicsDevice()
    {
        flushUploads();
        if (_device != VK_NULL_HANDLE)
            vkDeviceWaitIdle(_device);
        collectUploads(true);
        // Pending reads are dropped, uncalled.
        _readbacksQueued.clear();
        dropReadbacks(_readbacksRecorded);
        dropReadbacks(_readbacksInFlight);

        // Release the resources whose destructors need a live VkDevice and VMA before tearing down
        // native state, then drain their deferred destroys.
        releaseGpuReferences();
        flushDeferredDestroys(true);
        collectRetiredSwapchains(true);

        destroyComputeResources();
        destroyMultiDrawArgs();

        destroyBindlessFrameTables();
        _renderPipeline.reset();
        // After the last pipeline is gone; written back first if this run added to it.
        destroyShaderCaches();
        // Owns VkQueryPools — must die before the VkDevice.
        _vulkanGpuProfiler.reset();
        _gpuProfiler.reset();

        destroyRetiredUniformRingPools();
        if (_persistentDescriptorPool != VK_NULL_HANDLE)
            vkDestroyDescriptorPool(_device, _persistentDescriptorPool, nullptr);
        _uniformRing.reset();

        destroySamplers();
        destroyFallbackImages();

        destroyPerFrameResources();

        if (_uploadCommandPool != VK_NULL_HANDLE)
            vkDestroyCommandPool(_device, _uploadCommandPool, nullptr);

        destroyDepthResources();
        cleanupSwapchain();

        if (_vmaAllocator != VK_NULL_HANDLE)
            vmaDestroyAllocator(_vmaAllocator);
        if (_device != VK_NULL_HANDLE)
            vkDestroyDevice(_device, nullptr);
        if (_surface != VK_NULL_HANDLE)
            vkDestroySurfaceKHR(_instance, _surface, nullptr);
        if (_debugMessenger != VK_NULL_HANDLE) {
            auto fn = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(_instance, "vkDestroyDebugUtilsMessengerEXT"));
            if (fn) fn(_instance, _debugMessenger, nullptr);
        }
        if (_instance != VK_NULL_HANDLE)
            vkDestroyInstance(_instance, nullptr);

        spdlog::info("VulkanGraphicsDevice destroyed");
    }

    void VulkanGraphicsDevice::cleanupPartialInitialization() noexcept
    {
        if (_device != VK_NULL_HANDLE) {
            // No constructor stage submits GPU work, but idling keeps this safe if one ever does.
            (void)vkDeviceWaitIdle(_device);
        }

        // Constructor uploads were never submitted: run their retirement callbacks so the staging
        // allocations do not outlive VMA.
        std::vector<PendingUpload> pendingUploads;
        {
            std::lock_guard lock(_uploadMutex);
            pendingUploads.swap(_pendingUploads);
        }
        for (auto& upload : pendingUploads) {
            if (upload.retire) {
                try {
                    upload.retire();
                } catch (...) {
                    // Cleanup must never replace the initialization exception.
                }
            }
        }

        // Objects with destructors that call VkDevice/VMA must die first.
        destroyBindlessFrameTables();
        _renderPipeline.reset();
        // Made early in initialization, so a failure later owns them too.
        if (_device != VK_NULL_HANDLE) {
            destroyShaderCaches();
        }
        _vulkanGpuProfiler.reset();
        _gpuProfiler.reset();

        if (_device != VK_NULL_HANDLE) {
            destroyRetiredUniformRingPools();
            if (_persistentDescriptorPool != VK_NULL_HANDLE) {
                vkDestroyDescriptorPool(
                    _device, _persistentDescriptorPool, nullptr);
                _persistentDescriptorPool = VK_NULL_HANDLE;
            }
            destroySamplers();
        }
        // Each half (views, images) is skipped when its device or allocator is null.
        destroyFallbackImages();
        _uniformRing.reset();

        if (_device != VK_NULL_HANDLE) {
            destroyPerFrameResources();
            if (_uploadCommandPool != VK_NULL_HANDLE) {
                vkDestroyCommandPool(
                    _device, _uploadCommandPool, nullptr);
                _uploadCommandPool = VK_NULL_HANDLE;
            }
        }
        if (_vmaAllocator != VK_NULL_HANDLE) {
            destroyDepthResources();
        }
        if (_device != VK_NULL_HANDLE) {
            cleanupSwapchain();
        }

        if (_vmaAllocator != VK_NULL_HANDLE) {
            vmaDestroyAllocator(_vmaAllocator);
            _vmaAllocator = VK_NULL_HANDLE;
        }
        if (_device != VK_NULL_HANDLE) {
            vkDestroyDevice(_device, nullptr);
            _device = VK_NULL_HANDLE;
        }
        if (_surface != VK_NULL_HANDLE &&
            _instance != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(_instance, _surface, nullptr);
            _surface = VK_NULL_HANDLE;
        }
        if (_debugMessenger != VK_NULL_HANDLE &&
            _instance != VK_NULL_HANDLE) {
            const auto destroyMessenger =
                reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                    vkGetInstanceProcAddr(
                        _instance,
                        "vkDestroyDebugUtilsMessengerEXT"));
            if (destroyMessenger) {
                destroyMessenger(
                    _instance, _debugMessenger, nullptr);
            }
            _debugMessenger = VK_NULL_HANDLE;
        }
        if (_instance != VK_NULL_HANDLE) {
            vkDestroyInstance(_instance, nullptr);
            _instance = VK_NULL_HANDLE;
        }
    }

    void VulkanGraphicsDevice::initInstance(SDL_Window* window, const GraphicsDeviceOptions& options)
    {
        vkb::InstanceBuilder builder;
        builder.set_app_name("VisuTwin Engine")
               .set_engine_name("VisuTwin")
               .require_api_version(1, 3, 0);

        if (_validationEnabled) {
            builder.enable_validation_layers()
                   .set_debug_callback(vulkanValidationCallback)
                   .set_debug_callback_user_data_pointer(_validationErrorCount.get())
                   .set_debug_messenger_severity(
                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
                   .set_debug_messenger_type(
                       VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT);
        }

        // Extensions an API sharing the device asked for (GraphicsDeviceOptions).
        if (!options.vulkanInstanceExtensions.empty()) {
            const auto systemInfo = vkb::SystemInfo::get_system_info();
            for (const auto& extension : options.vulkanInstanceExtensions) {
                if (systemInfo && systemInfo.value().is_extension_available(extension.c_str())) {
                    builder.enable_extension(extension);
                } else {
                    spdlog::warn("Vulkan instance extension {} was asked for and is not available", extension);
                }
            }
        }

        // The extended colour spaces of an HDR swapchain.
        if (_hdrRequested) {
            const auto systemInfo = vkb::SystemInfo::get_system_info();
            if (systemInfo && systemInfo.value().is_extension_available(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) {
                builder.enable_extension(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
                _swapchainColorspaceExtension = true;
            } else {
                spdlog::info("HDR display output asked for, but the Vulkan instance has no extended colour spaces: SDR");
            }
        }

        auto result = builder.build();
        if (!result) {
            spdlog::error("Failed to create Vulkan instance: {}", result.error().message());
            return;
        }
        auto vkbInstance = result.value();
        _instance = vkbInstance.instance;
        _debugMessenger = vkbInstance.debug_messenger;
        if (_validationEnabled) {
            spdlog::info("Vulkan validation enabled");
        }

        if (!SDL_Vulkan_CreateSurface(window, _instance, nullptr, &_surface)) {
            spdlog::error("Failed to create Vulkan surface");
        }
    }

    void VulkanGraphicsDevice::initDevice(const GraphicsDeviceOptions& options)
    {
        // Vulkan 1.3: dynamic rendering and synchronization2 are core. vkb's
        // set_required_features_13() vets support but does not chain the struct into the device's
        // pNext; add_pNext does, and the builder keeps the pointers only through build(), so locals
        // suffice.
        VkPhysicalDeviceVulkan13Features features13{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        features13.dynamicRendering = VK_TRUE;
        features13.synchronization2 = VK_TRUE;

        // vkb::Instance is an aggregate with no such constructor: built field by field.
        vkb::Instance vkbInst{};
        vkbInst.instance = _instance;
        vkbInst.debug_messenger = _debugMessenger;
        vkb::PhysicalDeviceSelector selector{vkbInst};
        selector.set_surface(_surface)
                .set_minimum_version(1, 3);

        auto physResult = selector.select_devices();
        if (!physResult || physResult.value().empty()) {
            spdlog::error("Failed to select Vulkan physical device: {}",
                physResult ? std::string("no suitable device") : physResult.error().message());
            return;
        }

        // The DRIVER decides, not the enumeration order: the macOS SDK registers MoltenVK and
        // KosmicKrisp for one GPU under one name. MoltenVK is preferred (this backend is written
        // against it); VISUTWIN_VULKAN_DRIVER=<name> picks another by a case-insensitive match.
        const auto driverProperties = [](const VkPhysicalDevice device) {
            VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
            VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            properties.pNext = &driver;
            vkGetPhysicalDeviceProperties2(device, &properties);
            return driver;
        };
        const auto lowered = [](std::string text) {
            std::transform(text.begin(), text.end(), text.begin(),
                [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        };
        const char* requestedDriver = std::getenv("VISUTWIN_VULKAN_DRIVER");
        const std::string wanted = requestedDriver ? lowered(requestedDriver) : std::string();
        const auto& candidates = physResult.value();
        const vkb::PhysicalDevice* chosen = nullptr;
        // A device the application names (a headset's GPU) wins over the driver preference, when
        // this backend can run on it.
        if (options.vulkanPhysicalDevice) {
            if (const auto required = static_cast<VkPhysicalDevice>(options.vulkanPhysicalDevice(_instance))) {
                for (const auto& candidate : candidates) {
                    if (candidate.physical_device == required) {
                        chosen = &candidate;
                        break;
                    }
                }
                if (!chosen) {
                    spdlog::error("The Vulkan physical device asked for is not one this backend can use; "
                        "the choice falls back to the engine's");
                }
            }
        }
        for (const auto& candidate : candidates) {
            if (chosen) {
                break;
            }
            const auto driver = driverProperties(candidate.physical_device);
            const bool match = wanted.empty()
                ? driver.driverID == VK_DRIVER_ID_MOLTENVK
                : lowered(driver.driverName).find(wanted) != std::string::npos;
            if (match) {
                chosen = &candidate;
                break;
            }
        }
        if (!chosen) {
            if (!wanted.empty()) {
                spdlog::warn("VISUTWIN_VULKAN_DRIVER='{}' matches no suitable driver; using the first", requestedDriver);
            }
            chosen = &candidates.front();
        }
        auto vkbPhysical = *chosen;
        _physicalDevice = vkbPhysical.physical_device;

        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(_physicalDevice, &props);
        const auto chosenDriver = driverProperties(_physicalDevice);
        _moltenVk = chosenDriver.driverID == VK_DRIVER_ID_MOLTENVK;
        _volumeBlitSourceZByDestinationDepth = _moltenVk;
        spdlog::info("Vulkan device: {} ({} {}), apiVersion={}.{}.{}", props.deviceName,
            chosenDriver.driverName, chosenDriver.driverInfo,
            VK_API_VERSION_MAJOR(props.apiVersion),
            VK_API_VERSION_MINOR(props.apiVersion),
            VK_API_VERSION_PATCH(props.apiVersion));

        // So code sizing a texture from content clamps to this device's limit, not a literal.
        setMaxTextureSize(static_cast<int>(props.limits.maxImageDimension2D));
        setMaxComputeWorkgroupsPerDimension(std::min({props.limits.maxComputeWorkGroupCount[0],
            props.limits.maxComputeWorkGroupCount[1], props.limits.maxComputeWorkGroupCount[2]}));
        setMaxCubeMapSize(static_cast<int>(props.limits.maxImageDimensionCube));
        setMaxVolumeSize(static_cast<int>(props.limits.maxImageDimension3D));

        // Float colour attachments are optional; without half float, VSM falls back to PCF3 rather
        // than ask for a target the driver refuses.
        const auto colorRenderable = [this](const VkFormat format) {
            VkFormatProperties formatProps{};
            vkGetPhysicalDeviceFormatProperties(_physicalDevice, format, &formatProps);
            return (formatProps.optimalTilingFeatures &
                VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
        };
        setTextureHalfFloatRenderable(colorRenderable(VK_FORMAT_R16G16B16A16_SFLOAT));
        setTextureFloatRenderable(colorRenderable(VK_FORMAT_R32G32B32A32_SFLOAT));
        // Optional too (many mobile GPUs lack it); VulkanTexture samples such a format NEAREST.
        const auto linearFilterable = [this](const VkFormat format) {
            VkFormatProperties formatProps{};
            vkGetPhysicalDeviceFormatProperties(_physicalDevice, format, &formatProps);
            return (formatProps.optimalTilingFeatures &
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
        };
        setTextureFloatFilterable(linearFilterable(VK_FORMAT_R32_SFLOAT) &&
            linearFilterable(VK_FORMAT_R32G32B32A32_SFLOAT));
        // R16_UNORM is optional even to sample; R16_SFLOAT is always filterable.
        setTextureNorm16Filterable(linearFilterable(VK_FORMAT_R16_UNORM));
        // RG11B10F is a camera frame's scene format, blended and filtered: it needs both.
        {
            VkFormatProperties formatProps{};
            vkGetPhysicalDeviceFormatProperties(_physicalDevice, VK_FORMAT_B10G11R11_UFLOAT_PACK32, &formatProps);
            constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            setTextureRG11B10Renderable((formatProps.optimalTilingFeatures & required) == required);
        }

        // Must be set: left at the default 1, the RenderTarget clamp disables every multisampled
        // target.
        const VkSampleCountFlags framebufferSampleCounts =
            props.limits.framebufferColorSampleCounts &
            props.limits.framebufferDepthSampleCounts;
        for (const int candidate : {8, 4, 2}) {
            if (framebufferSampleCounts & vulkanSampleCountFlag(candidate)) {
                setMaxSamples(candidate);
                break;
            }
        }

        // Depth resolve is its own capability: ask rather than assume SAMPLE_ZERO. Without a mode,
        // multisampled depth is not resolved (the pass still antialiases).
        VkPhysicalDeviceDepthStencilResolveProperties depthResolveProps{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
        VkPhysicalDeviceProperties2 props2{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        props2.pNext = &depthResolveProps;
        vkGetPhysicalDeviceProperties2(_physicalDevice, &props2);
        // Depth and stencil must resolve with the SAME mode unless independentResolve: require
        // sample-zero in both.
        _depthResolveMode =
            (depthResolveProps.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) &&
            (depthResolveProps.supportedStencilResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
                ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT
                : VK_RESOLVE_MODE_NONE;
        spdlog::info("Vulkan MSAA: max {} samples, depth resolve {}", maxSamples(),
            _depthResolveMode == VK_RESOLVE_MODE_NONE ? "unsupported" : "sample-zero");
        spdlog::info("Vulkan limits: texture {}, cube {}, float renderable 16F={} 32F={} RG11B10F={}, 32F filterable={}",
            maxTextureSize(), maxCubeMapSize(),
            textureHalfFloatRenderable(), textureFloatRenderable(), textureRG11B10Renderable(), textureFloatFilterable());

        // Dynamic UBO offsets must be a multiple of this (256 on MoltenVK).
        _uboOffsetAlignment = std::max(
            props.limits.minUniformBufferOffsetAlignment,
            props.limits.minStorageBufferOffsetAlignment);
        if (_uboOffsetAlignment == 0) _uboOffsetAlignment = 256;

        // Requested through a Vulkan 1.0 features struct chained beside features13 for build().
        VkPhysicalDeviceFeatures supported{};
        vkGetPhysicalDeviceFeatures(_physicalDevice, &supported);
        _samplerAnisotropyEnabled = supported.samplerAnisotropy == VK_TRUE;
        // Capped at Metal's 16: the backends must filter at the same ratio.
        setMaxAnisotropy(_samplerAnisotropyEnabled
            ? std::min(16.0f, props.limits.maxSamplerAnisotropy) : 1.0f);

        // An optional feature that must be enabled before VK_BLEND_FACTOR_SRC1_* appears in a
        // pipeline; supportsDualSourceBlending() reports it.
        _dualSrcBlendEnabled = supported.dualSrcBlend == VK_TRUE;
        // A blend state and write mask per colour attachment (BlendState::setAttachment).
        _independentBlendEnabled = supported.independentBlend == VK_TRUE;
        // multiDraw as one indirect call: several draws per call and a nonzero first instance.
        _multiDrawIndirectEnabled = supported.multiDrawIndirect == VK_TRUE &&
            supported.drawIndirectFirstInstance == VK_TRUE;
        _storageImageExtendedFormats = supported.shaderStorageImageExtendedFormats == VK_TRUE;
        _textureCompressionAstcLdr = supported.textureCompressionASTC_LDR == VK_TRUE;
        _textureCompressionBc = supported.textureCompressionBC == VK_TRUE;
        _maxDualSrcDrawBuffers = _dualSrcBlendEnabled
            ? props.limits.maxFragmentDualSrcAttachments : 0;
        if (_dualSrcBlendEnabled) {
            spdlog::info("Vulkan dual-source blending: enabled "
                "(maxFragmentDualSrcAttachments={})", _maxDualSrcDrawBuffers);
        } else {
            spdlog::info("Vulkan dual-source blending: unsupported by this device");
        }

        VkPhysicalDeviceFeatures2 features2{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features2.features.samplerAnisotropy = _samplerAnisotropyEnabled ? VK_TRUE : VK_FALSE;
        features2.features.dualSrcBlend = _dualSrcBlendEnabled ? VK_TRUE : VK_FALSE;
        features2.features.independentBlend = _independentBlendEnabled ? VK_TRUE : VK_FALSE;
        features2.features.multiDrawIndirect = _multiDrawIndirectEnabled ? VK_TRUE : VK_FALSE;
        features2.features.drawIndirectFirstInstance = _multiDrawIndirectEnabled ? VK_TRUE : VK_FALSE;
        features2.features.shaderStorageImageExtendedFormats = _storageImageExtendedFormats ? VK_TRUE : VK_FALSE;

        // Under the portability subset only the features enabled through its own struct are
        // available: rendering into a volume slice needs imageView2DOn3DImage.
        VkPhysicalDevicePortabilitySubsetFeaturesKHR portabilityFeatures{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR};
        const bool portabilitySubset = vkbPhysical.is_extension_present(VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME);
        if (portabilitySubset) {
            VkPhysicalDeviceFeatures2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            query.pNext = &portabilityFeatures;
            vkGetPhysicalDeviceFeatures2(_physicalDevice, &query);
            portabilityFeatures.pNext = nullptr;
            _volumeSliceRendering = portabilityFeatures.imageView2DOn3DImage == VK_TRUE;
        }

        // The bindless table (bindlessTable.h): descriptor indexing, enabled only when everything
        // set 7 needs is there; its capacities come from the update-after-bind limits.
        VkPhysicalDeviceVulkan12Features features12Supported{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        {
            VkPhysicalDeviceFeatures2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            query.pNext = &features12Supported;
            vkGetPhysicalDeviceFeatures2(_physicalDevice, &query);
            features12Supported.pNext = nullptr;
        }
        VkPhysicalDeviceVulkan12Properties props12{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
        // maxPerSetDescriptors is only logged: it is a size every layout up to it is guaranteed,
        // not a limit (bindlessTable.h).
        VkPhysicalDeviceMaintenance3Properties props3{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
        {
            VkPhysicalDeviceProperties2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            query.pNext = &props12;
            props12.pNext = &props3;
            vkGetPhysicalDeviceProperties2(_physicalDevice, &query);
            props12.pNext = nullptr;
            props3.pNext = nullptr;
        }
        // The other sets' images and samplers count against the after-bind limits too: leave a
        // margin.
        constexpr uint32_t kOtherSetsMargin = 256;
        constexpr uint32_t kBindlessTableImages =
            kBindlessTableTextureCapacity + kBindlessTableTextureArrayCapacity + kBindlessTableVolumeCapacity;
        _descriptorIndexing =
            features12Supported.descriptorIndexing == VK_TRUE &&
            features12Supported.shaderSampledImageArrayNonUniformIndexing == VK_TRUE &&
            features12Supported.descriptorBindingPartiallyBound == VK_TRUE &&
            features12Supported.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE &&
            props.limits.maxBoundDescriptorSets > kBindlessTableVulkanSet &&
            props12.maxPerStageDescriptorUpdateAfterBindSamplers >= kBindlessTableSamplerCapacity + kOtherSetsMargin &&
            props12.maxPerStageDescriptorUpdateAfterBindSampledImages >= kBindlessTableImages + kOtherSetsMargin &&
            props12.maxDescriptorSetUpdateAfterBindSamplers >= kBindlessTableSamplerCapacity + kOtherSetsMargin &&
            props12.maxDescriptorSetUpdateAfterBindSampledImages >= kBindlessTableImages + kOtherSetsMargin;
        if (!_descriptorIndexing) {
            spdlog::error("Vulkan: this device has no descriptor indexing with update-after-bind sets, which the "
                "forward program's material maps need (bindlessTable.h): nothing lit renders");
        }
        VkPhysicalDeviceVulkan12Features features12Enable{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        features12Enable.descriptorIndexing = VK_TRUE;
        features12Enable.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        features12Enable.descriptorBindingPartiallyBound = VK_TRUE;
        features12Enable.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
        // Allowed where the driver has them, though the table's arrays are sized (Metal needs that).
        features12Enable.runtimeDescriptorArray = features12Supported.runtimeDescriptorArray;
        spdlog::info("Vulkan descriptor indexing: {} (bound sets {}, per set {}, samplers/stage {} after bind {}, "
            "sampled images/stage {} after bind {}, nonuniform {}, partially bound {}, runtime arrays {}); "
            "bindless table {} textures, {} samplers",
            _descriptorIndexing ? "enabled" : "not enabled", props.limits.maxBoundDescriptorSets,
            props3.maxPerSetDescriptors,
            props.limits.maxPerStageDescriptorSamplers, props12.maxPerStageDescriptorUpdateAfterBindSamplers,
            props.limits.maxPerStageDescriptorSampledImages, props12.maxPerStageDescriptorUpdateAfterBindSampledImages,
            features12Supported.shaderSampledImageArrayNonUniformIndexing == VK_TRUE,
            features12Supported.descriptorBindingPartiallyBound == VK_TRUE,
            features12Supported.runtimeDescriptorArray == VK_TRUE,
            bindlessTextureCapacity(), bindlessSamplerCapacity());

        for (const auto& extension : options.vulkanDeviceExtensions) {
            if (!vkbPhysical.enable_extension_if_present(extension)) {
                spdlog::warn("Vulkan device extension {} was asked for and is not available", extension);
            }
        }
        vkb::DeviceBuilder deviceBuilder{vkbPhysical};
        if (_descriptorIndexing) {
            deviceBuilder.add_pNext(&features12Enable);
        }
        deviceBuilder.add_pNext(&features13);
        deviceBuilder.add_pNext(&features2);
        if (portabilitySubset) {
            deviceBuilder.add_pNext(&portabilityFeatures);
        }
        auto devResult = deviceBuilder.build();
        if (!devResult) {
            spdlog::error("Failed to create Vulkan device: {}", devResult.error().message());
            return;
        }
        auto vkbDevice = devResult.value();
        _device = vkbDevice.device;

        const auto graphicsQueue =
            vkbDevice.get_queue(vkb::QueueType::graphics);
        const auto graphicsQueueFamily =
            vkbDevice.get_queue_index(vkb::QueueType::graphics);
        const auto presentQueue =
            vkbDevice.get_queue(vkb::QueueType::present);
        const auto presentQueueFamily =
            vkbDevice.get_queue_index(vkb::QueueType::present);
        if (!graphicsQueue || !graphicsQueueFamily ||
            !presentQueue || !presentQueueFamily) {
            spdlog::error(
                "Failed to retrieve required Vulkan graphics/presentation queues");
            return;
        }

        _graphicsQueue = graphicsQueue.value();
        _graphicsQueueFamily = graphicsQueueFamily.value();
        _presentQueue = presentQueue.value();
        _presentQueueFamily = presentQueueFamily.value();
        spdlog::info(
            "Vulkan queue families: graphics={}, present={}{}",
            _graphicsQueueFamily, _presentQueueFamily,
            _graphicsQueueFamily == _presentQueueFamily
                ? " (shared)" : " (dedicated presentation queue)");
    }

    std::shared_ptr<Shader> VulkanGraphicsDevice::createShaderFromCode(const ShaderDefinition& definition,
        const ShaderCode& code)
    {
        // A depth-only program may have no fragment stage at all (an ordinary shadow caster).
        const bool graphics = !code.vertexSpirv.empty() && (!code.fragmentSpirv.empty() || code.depthOnlyFragment);
        const bool compute = !code.computeSpirv.empty();
        if (!graphics && !compute) {
            spdlog::error("VulkanGraphicsDevice::createShaderFromCode('{}'): no SPIR-V for a vertex + fragment "
                "pair or a compute stage", definition.name);
            return nullptr;
        }
        // The forward family: the pipeline picks a vertex stage per draw by layout and features
        // (VulkanRenderPipeline::create), by entry name.
        const auto family = [&code](const char* name) -> const std::vector<uint32_t>* {
            for (const auto& entry : code.vertexFamily) {
                if (entry.name == name) {
                    return &entry.words;
                }
            }
            return nullptr;
        };
        const auto data = [](const std::vector<uint32_t>* words) { return words ? words->data() : nullptr; };
        const auto size = [](const std::vector<uint32_t>* words) { return words ? words->size() : size_t{0}; };
        // An ...InstancedVertex entry reads the per-instance attributes itself.
        // The entry the variant names when it reads an instance colour, else the colourless one.
        const auto* instanced = definition.vshader == "forwardInstancedColorVertex" ? family("forwardInstancedColorVertex") : nullptr;
        if (!instanced) {
            instanced = family("forwardInstancedVertex");
        }
        if (!instanced && definition.vshader.ends_with("InstancedVertex") && !code.vertexSpirv.empty()) {
            instanced = &code.vertexSpirv;
        }
        const auto* sky = family("forwardSkyVertex");
        const auto* color = family("forwardColorVertex");
        const auto* point = family("forwardPointVertex");
        const auto* dynamicBatch = family("forwardDynamicBatchVertex");
        const auto* skinned = family("forwardSkinnedVertex");
        const auto* morphed = family("forwardMorphedVertex");
        const auto* skinnedMorphed = family("forwardSkinnedMorphedVertex");
        const bool fragment = graphics && !code.fragmentSpirv.empty();
        auto shader = std::make_shared<VulkanShader>(this, definition,
            graphics ? code.vertexSpirv.data() : nullptr, code.vertexSpirv.size(),
            fragment ? code.fragmentSpirv.data() : nullptr, fragment ? code.fragmentSpirv.size() : 0,
            data(instanced), size(instanced), data(sky), size(sky), data(color), size(color),
            data(point), size(point), data(dynamicBatch), size(dynamicBatch), data(skinned), size(skinned),
            data(morphed), size(morphed), data(skinnedMorphed), size(skinnedMorphed),
            code.specializeFeatures,
            compute ? code.computeSpirv.data() : nullptr, code.computeSpirv.size());
        if (shader && code.depthOnlyFragment && fragment) {
            shader->setDepthOnlyFragment(true);
        }
        return shader;
    }

    std::shared_ptr<Shader> VulkanGraphicsDevice::createShader(
        const ShaderDefinition& definition, const std::string& sourceCode)
    {
        // A shader from SOURCE is a custom one: GLSL compiled at run time through shaderc. The
        // engine's programs are Slang (createShaderFromCode); MSL is refused explicitly.
        if (sourceCode.empty()) {
            spdlog::error("VulkanGraphicsDevice::createShader('{}'): no source", definition.name);
            return nullptr;
        }
        if (!looksLikeGlsl(sourceCode)) {
            spdlog::error("VulkanGraphicsDevice::createShader('{}'): custom MSL cannot be used by Vulkan; "
                "provide GLSL", definition.name);
            return nullptr;
        }
        if (!vulkanShaderCompilerAvailable()) {
            spdlog::error("VulkanGraphicsDevice::createShader('{}'): runtime GLSL requires shaderc, which this "
                "build lacks", definition.name);
            return nullptr;
        }

        if (!definition.cshader.empty()) {
            auto computeSpv = vulkanCompileGlsl(sourceCode,
                VulkanShaderStage::Compute, definition.name + ".comp");
            if (computeSpv.empty()) {
                return nullptr;
            }
            return std::make_shared<VulkanShader>(this, definition,
                nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0,
                nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0,
                nullptr, 0, nullptr, 0, false,
                computeSpv.data(), computeSpv.size());
        }

        // Compiled twice, with VT_VERTEX_SHADER / VT_FRAGMENT_SHADER defined, for #ifdef stage
        // guards.
        auto vertSpv = vulkanCompileGlsl(sourceCode, VulkanShaderStage::Vertex,
            definition.name + ".vert", {{"VT_VERTEX_SHADER", "1"}});
        auto fragSpv = vulkanCompileGlsl(sourceCode, VulkanShaderStage::Fragment,
            definition.name + ".frag", {{"VT_FRAGMENT_SHADER", "1"}});
        if (vertSpv.empty() || fragSpv.empty()) {
            spdlog::error("VulkanGraphicsDevice::createShader('{}'): custom GLSL failed", definition.name);
            return nullptr;
        }
        spdlog::info("VulkanGraphicsDevice::createShader('{}'): compiled custom GLSL at runtime", definition.name);
        return std::make_shared<VulkanShader>(this, definition,
            vertSpv.data(), vertSpv.size(),
            fragSpv.data(), fragSpv.size());
    }

    std::unique_ptr<gpu::HardwareTexture> VulkanGraphicsDevice::createGPUTexture(Texture* texture)
    {
        return std::make_unique<gpu::VulkanTexture>(texture);
    }

    std::shared_ptr<VertexBuffer> VulkanGraphicsDevice::createVertexBuffer(
        const std::shared_ptr<VertexFormat>& format, int numVertices,
        const VertexBufferOptions& options)
    {
        return std::make_shared<VulkanVertexBuffer>(this, format, numVertices, options);
    }

    std::shared_ptr<VertexBuffer> VulkanGraphicsDevice::createVertexBufferFromNativeBuffer(
        const std::shared_ptr<VertexFormat>& format, int numVertices, void* nativeBuffer)
    {
        const VkBuffer buffer = reinterpret_cast<VkBuffer>(nativeBuffer);
        if (buffer == VK_NULL_HANDLE) return nullptr;
        return std::make_shared<VulkanVertexBuffer>(this, format, numVertices, buffer);
    }

    std::shared_ptr<IndexBuffer> VulkanGraphicsDevice::createIndexBuffer(
        IndexFormat format, int numIndices, const std::vector<uint8_t>& data)
    {
        auto ib = std::make_shared<VulkanIndexBuffer>(this, format, numIndices);
        if (!data.empty()) ib->setData(data);
        return ib;
    }

    std::shared_ptr<RenderTarget> VulkanGraphicsDevice::createRenderTarget(
        const RenderTargetOptions& options)
    {
        const ScopedMilliseconds timer(renderTargetCreationTimeTotal());   // stats.misc
        // The buffers may not have their device yet; RenderTarget's constructor asserts on one.
        RenderTargetOptions opts = options;
        if (!opts.graphicsDevice) {
            opts.graphicsDevice = this;
        }
        return std::make_shared<VulkanRenderTarget>(opts);
    }

    bool VulkanGraphicsDevice::supportsCompressedFormat(const PixelFormat format) const
    {
        if (!isCompressedPixelFormat(format)) {
            return true;
        }
        if (_physicalDevice == VK_NULL_HANDLE) {
            return false;
        }
        switch (format) {
            case PixelFormat::PIXELFORMAT_ASTC_4x4:
            case PixelFormat::PIXELFORMAT_ASTC_5x5:
            case PixelFormat::PIXELFORMAT_ASTC_6x6:
            case PixelFormat::PIXELFORMAT_ASTC_8x8:
            case PixelFormat::PIXELFORMAT_ASTC_10x10:
            case PixelFormat::PIXELFORMAT_ASTC_12x12:
                if (!_textureCompressionAstcLdr) return false;
                break;
            case PixelFormat::PIXELFORMAT_DXT1:
            case PixelFormat::PIXELFORMAT_DXT3:
            case PixelFormat::PIXELFORMAT_DXT5:
            case PixelFormat::PIXELFORMAT_BC4:
            case PixelFormat::PIXELFORMAT_BC5:
            case PixelFormat::PIXELFORMAT_BC6H:
            case PixelFormat::PIXELFORMAT_BC7:
                if (!_textureCompressionBc) return false;
                break;
            default:
                return false;
        }
        // The feature promises the family; the format must still sample with optimal tiling.
        const VkFormat vkFormat = vulkanMapPixelFormat(format);
        if (vkFormat == VK_FORMAT_UNDEFINED) {
            return false;
        }
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(_physicalDevice, vkFormat, &properties);
        return (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
    }
}

#endif // VISUTWIN_HAS_VULKAN

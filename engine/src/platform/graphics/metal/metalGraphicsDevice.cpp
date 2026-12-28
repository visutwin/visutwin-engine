// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.09.2025
//
// MetalGraphicsDevice: construction, teardown, resource creation and capabilities; the rest
// lives in metalGraphicsDevice<Component>.cpp.
#include <cmath>
#include <CoreGraphics/CoreGraphics.h>
#include "metalGraphicsDevice.h"
#include "platform/graphics/bindlessTable.h"
#include "platform/graphics/displayHeadroom.h"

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
#include "core/hash.h"

namespace visutwin::canvas
{
    using metal::MetalBackBufferRenderTarget;

    namespace
    {
        struct SceneData
        {
            simd::float4x4 projViewMatrix;
        };

        struct ModelData
        {
            simd::float4x4 modelMatrix;
            simd::float4x4 normalMatrix;
        };
    }

    size_t MetalGraphicsDevice::DepthStencilCacheKeyHash::operator()(
        const DepthStencilCacheKey& key) const noexcept
    {
        size_t hash = std::hash<uint32_t>{}(key.frontState);
        hashCombine(hash, std::hash<uint32_t>{}(key.backState));
        hashCombine(hash, std::hash<bool>{}(key.depthTest));
        hashCombine(hash, std::hash<bool>{}(key.depthWrite));
        hashCombine(hash, std::hash<uint8_t>{}(static_cast<uint8_t>(key.depthFunc)));
        return hash;
    }

    MetalGraphicsDevice::MetalGraphicsDevice(const GraphicsDeviceOptions& options):
        _window(options.window),
        _device(nullptr),
        _commandQueue(nullptr),
        _metalLayer(nullptr)
    {
        _renderPassEncoder = nullptr;

        _metalLayer = static_cast<CA::MetalLayer*>(options.swapChain);
        assert(_metalLayer && "Missing CAMetalLayer swap chain");

        _device = _metalLayer->device();
        assert(_device && "CAMetalLayer has no Metal device");

        _metalLayer->setDevice(_device);
        // HDR: half floats in extended sRGB, so the gamma-encoded values the passes write stay valid
        // and those above 1 show brighter than SDR white. Only on a display with headroom.
        _backBufferPixelFormat = MTL::PixelFormatBGRA8Unorm;
        if (options.displayFormat == DisplayFormat::HDR) {
            const double potential = displayHdrHeadroom(options.window);
            if (potential > 1.0) {
                _backBufferPixelFormat = MTL::PixelFormatRGBA16Float;
                CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceExtendedSRGB);
                _metalLayer->setColorspace(colorSpace);
                CGColorSpaceRelease(colorSpace);
                _metalLayer->setWantsExtendedDynamicRangeContent(true);
                setHdr(true);
                spdlog::info("HDR display output: extended sRGB, up to {:.1f}x SDR white", potential);
            } else {
                spdlog::info("HDR display output asked for, but the display has no headroom: SDR");
            }
        }
        _metalLayer->setPixelFormat(_backBufferPixelFormat);
        // DEVIATION: the drawable is not framebuffer-only, so a later back-buffer pass of the
        // frame can load what an earlier one drew (upstream's back buffer persists).
        _metalLayer->setFramebufferOnly(false);
        // Display sync forced ON for vsync (SDL's renderer may have turned it off) and THREE
        // drawables: with two, a fullscreen space halves the frame rate (AGENTS.md, frame pacing).
        initVsync(options.vsync);
        _metalLayer->setDisplaySyncEnabled(options.vsync);
        _metalLayer->setMaximumDrawableCount(3);

        _commandQueue = _device->newCommandQueue();
        assert(_commandQueue && "Failed to create Metal command queue");

        // Clamps RenderTargetOptions::samples; the base default of 1 would disable all MSAA.
        for (const int candidate : {8, 4, 2}) {
            if (_device->supportsTextureSampleCount(static_cast<NS::UInteger>(candidate))) {
                setMaxSamples(candidate);
                break;
            }
        }

        // No runtime query exists: the feature-set tables give 16384 from Apple3 / Mac2 on.
        const bool largeTextures = _device->supportsFamily(MTL::GPUFamilyApple3) ||
            _device->supportsFamily(MTL::GPUFamilyMac2);
        setMaxTextureSize(largeTextures ? 16384 : 8192);
        setMaxCubeMapSize(largeTextures ? 16384 : 8192);
        setMaxVolumeSize(2048);   // on every family

        // 16 on every family; published so both backends' samplers read one number.
        setMaxAnisotropy(16.0f);

        // Metal publishes no limit; MoltenVK's 2^30, so both backends spread dispatches alike.
        setMaxComputeWorkgroupsPerDimension(1u << 30);

        // Renderable on every GPU this backend runs on.
        setTextureHalfFloatRenderable(true);
        setTextureFloatRenderable(true);
        setTextureRG11B10Renderable(true);
        // Optional on the older Apple GPU families.
        setTextureFloatFilterable(_device->supports32BitFloatFiltering());
        setTextureNorm16Filterable(true);

        spdlog::info("Metal limits: {} samples, texture {}, cube {}, anisotropy {}",
            maxSamples(), maxTextureSize(), maxCubeMapSize(), maxAnisotropy());
        spdlog::info("Metal back buffer: {}x MSAA", resolveBackBufferSamples(options.antialias));

        // The cache's entry for the default texture state: trilinear (without a mip filter Metal
        // samples mip 0 only), repeat, the device's anisotropy.
        _samplerCache.init(_device, maxAnisotropy());
        _defaultSampler = _samplerCache.defaultSampler();

        // Quad passes: clamp (their taps cross the frame edge) and no anisotropy. The mip filter
        // must be linear, or level() reads level 0 (AGENTS.md, quad passes reach mips).
        auto* postDesc = MTL::SamplerDescriptor::alloc()->init();
        postDesc->setMinFilter(MTL::SamplerMinMagFilterLinear);
        postDesc->setMagFilter(MTL::SamplerMinMagFilterLinear);
        postDesc->setMipFilter(MTL::SamplerMipFilterLinear);
        postDesc->setSAddressMode(MTL::SamplerAddressModeClampToEdge);
        postDesc->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
        _postSampler = _device->newSamplerState(postDesc);
        postDesc->release();

        // Quad sampler slots 1 and 2 (Slang cannot declare a constexpr sampler): nearest clamp for
        // depth taps, and a linear less-equal comparison sampler.
        auto* pointDesc = MTL::SamplerDescriptor::alloc()->init();
        pointDesc->setMinFilter(MTL::SamplerMinMagFilterNearest);
        pointDesc->setMagFilter(MTL::SamplerMinMagFilterNearest);
        pointDesc->setMipFilter(MTL::SamplerMipFilterNotMipmapped);
        pointDesc->setSAddressMode(MTL::SamplerAddressModeClampToEdge);
        pointDesc->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
        _quadPointSampler = _device->newSamplerState(pointDesc);
        pointDesc->release();
        auto* compareDesc = MTL::SamplerDescriptor::alloc()->init();
        compareDesc->setMinFilter(MTL::SamplerMinMagFilterLinear);
        compareDesc->setMagFilter(MTL::SamplerMinMagFilterLinear);
        compareDesc->setMipFilter(MTL::SamplerMipFilterNotMipmapped);
        compareDesc->setSAddressMode(MTL::SamplerAddressModeClampToEdge);
        compareDesc->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
        compareDesc->setCompareFunction(MTL::CompareFunctionLessEqual);
        _quadCompareSampler = _device->newSamplerState(compareDesc);
        compareDesc->release();

        // Nothing reads them (no grid, zeroed parameters); the size need only be valid.
        constexpr size_t kClusterEmptyBytes = 4096;
        for (MTL::Buffer** buffer : {&_clusterEmptyLightBuffer, &_clusterEmptyCellBuffer}) {
            *buffer = _device->newBuffer(kClusterEmptyBytes, MTL::ResourceStorageModeShared);
            std::memset((*buffer)->contents(), 0, kClusterEmptyBytes);
        }

        auto* depthDesc = MTL::DepthStencilDescriptor::alloc()->init();
        // The four test/write combinations. LessEqual: the skybox draws at the cleared depth 1.
        depthDesc->setDepthCompareFunction(MTL::CompareFunctionLessEqual);
        depthDesc->setDepthWriteEnabled(true);
        _defaultDepthStencilState = _device->newDepthStencilState(depthDesc);

        depthDesc->setDepthWriteEnabled(false);
        _noWriteDepthStencilState = _device->newDepthStencilState(depthDesc);

        depthDesc->setDepthCompareFunction(MTL::CompareFunctionAlways);
        depthDesc->setDepthWriteEnabled(true);
        _noTestDepthStencilState = _device->newDepthStencilState(depthDesc);

        depthDesc->setDepthWriteEnabled(false);
        _noTestNoWriteDepthStencilState = _device->newDepthStencilState(depthDesc);
        depthDesc->release();

        _renderPipeline = std::make_unique<MetalRenderPipeline>(this);
        _computePipeline = std::make_unique<MetalComputePipeline>(this);

        // Model data (slot 2) per draw; the material (3) and lighting (4) blocks when they change,
        // in slots sized for the lighting block. Both start small and double inside a frame.
        static constexpr size_t kInitialDrawsPerFrame = 256;
        _transformRing = std::make_unique<MetalUniformRingBuffer>(
            _device, kInitialDrawsPerFrame, sizeof(ModelData), "TransformRing");
        _uniformRing = std::make_unique<MetalUniformRingBuffer>(
            _device, kInitialDrawsPerFrame, sizeof(MetalUniformBinder::LightingUniforms), "UniformRing");

        // Matrix palettes (batches and skins); grows at a frame boundary.
        _paletteRing = std::make_unique<MetalPaletteRingBuffer>(_device, _frameGate, "PaletteRing");

        // Only where stage-boundary sampling is supported; off until setEnabled(true).
        _metalGpuProfiler = gpu::MetalGpuProfiler::create(_device);
        _gpuProfiler = _metalGpuProfiler;

        RenderTargetOptions backBufferOptions;
        backBufferOptions.graphicsDevice = this;
        backBufferOptions.name = "MetalBackBuffer";
        backBufferOptions.samples = samples();
        setBackBuffer(std::make_shared<MetalBackBufferRenderTarget>(backBufferOptions));
    }

    MetalGraphicsDevice::~MetalGraphicsDevice()
    {
        if (!_insideFrame) {
            // A slot waitForNextFrame took for a frame that never started: the drain waits for it too.
            if (_frameSlotTaken) {
                _frameGate.releaseFrameOnCompletion(nullptr);
                _frameSlotTaken = false;
            }
            _frameGate.drainAllFrames();
        }
        if (_preparedDrawable) {
            _preparedDrawable->release();
            _preparedDrawable = nullptr;
        }
        dropReadbacks();
        if (_renderPassEncoder) {
            if (_encoderDebugGroupOpen) { _renderPassEncoder->popDebugGroup(); _encoderDebugGroupOpen = false; }
            _renderPassEncoder->endEncoding();
            _renderPassEncoder = nullptr;
        }

        // First, while this device and the base's members exist: left to the base's destructors,
        // the last bound render target is freed after the registry it erases itself from.
        releaseGpuReferences();

        // _pipelineState is borrowed from the pipeline cache.
        _pipelineState = nullptr;

        releaseBindlessTable();
        // Borrowed from the sampler cache, which releases it with the rest.
        _defaultSampler = nullptr;
        _samplerCache.release();

        if (_postSampler) {
            _postSampler->release();
            _postSampler = nullptr;
        }
        if (_quadPointSampler) {
            _quadPointSampler->release();
            _quadPointSampler = nullptr;
        }
        if (_quadCompareSampler) {
            _quadCompareSampler->release();
            _quadCompareSampler = nullptr;
        }

        if (_defaultDepthStencilState) {
            _defaultDepthStencilState->release();
            _defaultDepthStencilState = nullptr;
        }
        if (_noWriteDepthStencilState) {
            _noWriteDepthStencilState->release();
            _noWriteDepthStencilState = nullptr;
        }
        if (_noTestDepthStencilState) {
            _noTestDepthStencilState->release();
            _noTestDepthStencilState = nullptr;
        }
        if (_noTestNoWriteDepthStencilState) {
            _noTestNoWriteDepthStencilState->release();
            _noTestNoWriteDepthStencilState = nullptr;
        }
        for (auto& [_, state] : _stencilStateCache) {
            if (state) {
                state->release();
            }
        }
        _stencilStateCache.clear();

        for (MTL::Texture** texture : {&_backBufferMsaaColor, &_backBufferDepthResolve}) {
            if (*texture) {
                (*texture)->release();
                *texture = nullptr;
            }
        }
        if (_backBufferDepthTexture) {
            _backBufferDepthTexture->release();
            _backBufferDepthTexture = nullptr;
        }

        for (auto& slot : _clusterBufferSets) {
            for (auto& set : slot) {
                if (set.light) {
                    set.light->release();
                }
                if (set.cell) {
                    set.cell->release();
                }
            }
            slot.clear();
        }
        for (MTL::Buffer** buffer : {&_clusterEmptyLightBuffer, &_clusterEmptyCellBuffer}) {
            if (*buffer) {
                (*buffer)->release();
                *buffer = nullptr;
            }
        }
        _clusterLightBuffer = nullptr;
        _clusterCellBuffer = nullptr;


        // Whatever was encoded and never reached a frame end still runs.
        flushCommands();

        if (_framePool) {
            _framePool->release();
            _framePool = nullptr;
        }

        if (_commandQueue) {
            _commandQueue->release();
            _commandQueue = nullptr;
        }

        if (_device && _ownsDevice) {
            _device->release();
            _device = nullptr;
        }
    }

    std::pair<int, int> MetalGraphicsDevice::size() const
    {
        // Without an SDL window (hosted by another app) the layer gives the drawable size.
        if (!_window) {
            const CGSize s = _metalLayer->drawableSize();
            return {static_cast<int>(s.width), static_cast<int>(s.height)};
        }
        int w, h;
        SDL_GetWindowSizeInPixels(_window, &w, &h);
        // Under a maxPixelRatio cap the layer scales the smaller drawable up to the window.
        const float ratio = pixelRatio();
        if (ratio < devicePixelRatio()) {
            const auto [pw, ph] = windowSizeInPoints();
            return {static_cast<int>(std::floor(static_cast<float>(pw) * ratio)),
                    static_cast<int>(std::floor(static_cast<float>(ph) * ratio))};
        }
        return {w, h};
    }

    float MetalGraphicsDevice::devicePixelRatio() const
    {
        const float density = _window ? SDL_GetWindowPixelDensity(_window) : 0.0f;
        return density > 0.0f ? density : 1.0f;
    }

    std::pair<int, int> MetalGraphicsDevice::windowSizeInPoints() const
    {
        int w = 0, h = 0;
        if (_window) {
            SDL_GetWindowSize(_window, &w, &h);
        }
        return {w, h};
    }


    std::shared_ptr<Shader> MetalGraphicsDevice::createShader(const ShaderDefinition& definition,
        const std::string& sourceCode)
    {
        return std::make_shared<MetalShader>(this, definition, sourceCode);
    }

    std::shared_ptr<Shader> MetalGraphicsDevice::createShaderFromCode(const ShaderDefinition& definition,
        const ShaderCode& code)
    {
        std::shared_ptr<MetalShader> shader;
        if (!code.metalLibrary.empty()) {
            shader = std::make_shared<MetalShader>(this, definition, code.metalLibrary);
        } else if (!code.metalSource.empty()) {
            shader = std::make_shared<MetalShader>(this, definition, code.metalSource);
        } else {
            spdlog::error("MetalGraphicsDevice::createShaderFromCode('{}'): no MSL source and no metallib",
                definition.name);
            return nullptr;
        }
        shader->setSpecializeFeatures(code.specializeFeatures);
        // An MSL kernel declares no workgroup size, so the Slang source's travels with the code.
        shader->setComputeThreadGroupSize(code.computeThreadGroupSize);
        return shader;
    }

    std::unique_ptr<gpu::HardwareTexture> MetalGraphicsDevice::createGPUTexture(Texture* texture)
    {
        auto hwTexture = std::make_unique<gpu::MetalTexture>(texture);
        hwTexture->create(this);
        return hwTexture;
    }

    std::shared_ptr<VertexBuffer> MetalGraphicsDevice::createVertexBuffer(const std::shared_ptr<VertexFormat>& format,
        const int numVertices, const VertexBufferOptions& options)
    {
        return std::make_shared<MetalVertexBuffer>(this, format, numVertices, options);
    }

    std::shared_ptr<VertexBuffer> MetalGraphicsDevice::createVertexBufferFromMTLBuffer(
        const std::shared_ptr<VertexFormat>& format,
        int numVertices, MTL::Buffer* externalBuffer)
    {
        return std::make_shared<MetalVertexBuffer>(this, format, numVertices, externalBuffer);
    }

    std::shared_ptr<VertexBuffer> MetalGraphicsDevice::createVertexBufferFromNativeBuffer(
        const std::shared_ptr<VertexFormat>& format,
        int numVertices, void* nativeBuffer)
    {
        return createVertexBufferFromMTLBuffer(format, numVertices, static_cast<MTL::Buffer*>(nativeBuffer));
    }


    std::shared_ptr<IndexBuffer> MetalGraphicsDevice::createIndexBuffer(const IndexFormat format, const int numIndices,
        const std::vector<uint8_t>& data)
    {
        auto indexBuffer = std::make_shared<MetalIndexBuffer>(this, format, numIndices);
        if (!data.empty()) {
            indexBuffer->setData(data);
        }
        return indexBuffer;
    }

    std::shared_ptr<RenderTarget> MetalGraphicsDevice::createRenderTarget(const RenderTargetOptions& options)
    {
        const ScopedMilliseconds timer(renderTargetCreationTimeTotal());   // stats.misc
        return std::make_shared<MetalRenderTarget>(options);
    }


    bool MetalGraphicsDevice::beginGpuCapture(const std::string& path)
    {
        if (!_device || _gpuCaptureActive) {
            return false;
        }
        auto* manager = MTL::CaptureManager::sharedCaptureManager();
        if (!manager->supportsDestination(MTL::CaptureDestinationGPUTraceDocument)) {
            spdlog::error("GPU capture: Metal writes no GPU trace document; set MTL_CAPTURE_ENABLED=1 before "
                "the device is created");
            return false;
        }
        // Work encoded before the capture belongs to another frame: submitted now, it stays out.
        flushCommands();
        auto* descriptor = MTL::CaptureDescriptor::alloc()->init();
        descriptor->setCaptureObject(_device);
        descriptor->setDestination(MTL::CaptureDestinationGPUTraceDocument);
        descriptor->setOutputURL(NS::URL::fileURLWithPath(NS::String::string(path.c_str(), NS::UTF8StringEncoding)));
        NS::Error* error = nullptr;
        _gpuCaptureActive = manager->startCapture(descriptor, &error);
        descriptor->release();
        if (!_gpuCaptureActive) {
            spdlog::error("GPU capture to '{}' failed: {}", path,
                error && error->localizedDescription() ? error->localizedDescription()->utf8String() : "unknown");
            return false;
        }
        spdlog::info("GPU capture started: {}", path);
        return true;
    }

    void MetalGraphicsDevice::endGpuCapture()
    {
        if (!_gpuCaptureActive) {
            return;
        }
        // The frame's work still in the open command buffer belongs in the capture.
        flushCommands();
        MTL::CaptureManager::sharedCaptureManager()->stopCapture();
        _gpuCaptureActive = false;
        spdlog::info("GPU capture finished");
    }


    bool MetalGraphicsDevice::supportsCompressedFormat(const PixelFormat format) const
    {
        if (!isCompressedPixelFormat(format)) {
            return true;
        }
        if (!_device) {
            return false;
        }
        switch (format) {
            case PixelFormat::PIXELFORMAT_ASTC_4x4:
            case PixelFormat::PIXELFORMAT_ASTC_5x5:
            case PixelFormat::PIXELFORMAT_ASTC_6x6:
            case PixelFormat::PIXELFORMAT_ASTC_8x8:
            case PixelFormat::PIXELFORMAT_ASTC_10x10:
            case PixelFormat::PIXELFORMAT_ASTC_12x12:
                // ASTC LDR is part of the Apple GPU family from Apple2 on.
                return _device->supportsFamily(MTL::GPUFamilyApple2);
            case PixelFormat::PIXELFORMAT_DXT1:
            case PixelFormat::PIXELFORMAT_DXT3:
            case PixelFormat::PIXELFORMAT_DXT5:
            case PixelFormat::PIXELFORMAT_BC4:
            case PixelFormat::PIXELFORMAT_BC5:
            case PixelFormat::PIXELFORMAT_BC6H:
            case PixelFormat::PIXELFORMAT_BC7:
                return _device->supportsBCTextureCompression();
            default:
                return false;
        }
    }

    void MetalGraphicsDevice::addBackendResourceCounts(LiveResourceCounts& counts) const
    {
        counts.renderPipelines = _renderPipeline ? _renderPipeline->count() : 0;
        counts.computePipelines = _computePipeline ? _computePipeline->count() : 0;
    }
}

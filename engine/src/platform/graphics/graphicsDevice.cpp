// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#include <cmath>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <cstring>

#include "graphicsDevice.h"
#include "bindlessResidency.h"
#include "textureSamplerState.h"
#include "scene/materials/material.h"

#include "computeInstanceCuller.h"
#include "vertexFormat.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    bool GraphicsDevice::supportsCompressedFormat(const PixelFormat format) const
    {
        return !isCompressedPixelFormat(format);
    }

    PixelFormat GraphicsDevice::preferredCompressedRgbaFormat() const
    {
        for (const PixelFormat candidate : {PixelFormat::PIXELFORMAT_ASTC_4x4,
                                            PixelFormat::PIXELFORMAT_BC7,
                                            PixelFormat::PIXELFORMAT_DXT5}) {
            if (supportsCompressedFormat(candidate)) {
                return candidate;
            }
        }
        return PixelFormat::PIXELFORMAT_RGBA8;
    }

    PixelFormat GraphicsDevice::renderableHdrFormat(const std::span<const PixelFormat> formats) const
    {
        for (const PixelFormat format : formats) {
            switch (format) {
            case PixelFormat::PIXELFORMAT_RG11B10F:
                if (textureRG11B10Renderable()) {
                    return format;
                }
                break;
            case PixelFormat::PIXELFORMAT_RGBA16F:
                if (textureHalfFloatRenderable()) {
                    return format;
                }
                break;
            case PixelFormat::PIXELFORMAT_RGBA32F:
                if (textureFloatRenderable()) {
                    return format;
                }
                break;
            case PixelFormat::PIXELFORMAT_RGBA8:
                return format;
            default:
                break;
            }
        }
        return PixelFormat::PIXELFORMAT_RGBA8;
    }

    void logUnsupportedDeviceFeature(const char* name)
    {
        spdlog::warn("GraphicsDevice::{} is not implemented by the active backend — "
            "the feature it drives will be missing from the rendered output", name);
    }

    namespace
    {
        struct QuadVertex
        {
            float position[3];
            float normal[3];
            float uv0[2];
            float tangent[4];
            float uv1[2];
        };
    }

    GraphicsDevice::~GraphicsDevice() {
        // Backends detach at the top of their own destructors; this catches one that did not.
        detachResources();

        if (_quadVertexBuffer) {
            _quadVertexBuffer.reset();
        }

        if (_gpuProfiler) {
            _gpuProfiler.reset();
        }
    }

    void GraphicsDevice::releaseGpuReferences()
    {
        _shader.reset();
        _shaderCache.clear();
        _vertexBuffers.clear();
        _quadVertexBuffer.reset();
        _renderTarget.reset();
        _backBuffer.reset();
        _textures.clear();
        _gpuProfiler.reset();
        detachResources();
    }

    GraphicsDevice::LiveResourceCounts GraphicsDevice::liveResourceCounts()
    {
        LiveResourceCounts counts;
        std::lock_guard lock(_liveResourcesMutex);
        counts.textures = static_cast<int>(_liveTextures.size());
        counts.renderTargets = static_cast<int>(_liveRenderTargets.size());
        counts.indexBuffers = static_cast<int>(_liveIndexBuffers.size());
        for (const VertexBuffer* buffer : _liveVertexBuffers) {
            ++(buffer->storageUse() ? counts.storageBuffers : counts.vertexBuffers);
        }
        counts.shaders = _liveShaders->load(std::memory_order_relaxed);
        addBackendResourceCounts(counts);
        return counts;
    }

    void GraphicsDevice::detachResources()
    {
        // Out of the registries first, so a destructor and these loops never both walk them.
        // Targets before textures: a target's attachments are textures.
        std::unordered_set<RenderTarget*> targets;
        std::unordered_set<VertexBuffer*> vertexBuffers;
        std::unordered_set<IndexBuffer*> indexBuffers;
        std::unordered_set<Texture*> textures;
        {
            std::lock_guard lock(_liveResourcesMutex);
            targets.swap(_liveRenderTargets);
            vertexBuffers.swap(_liveVertexBuffers);
            indexBuffers.swap(_liveIndexBuffers);
            textures.swap(_liveTextures);
        }
        for (RenderTarget* target : targets) {
            target->detachFromDevice();
        }
        for (VertexBuffer* buffer : vertexBuffers) {
            buffer->detachFromDevice();
        }
        for (IndexBuffer* buffer : indexBuffers) {
            buffer->detachFromDevice();
        }
        for (Texture* texture : textures) {
            texture->detachFromDevice();
        }
    }

    uint64_t GraphicsDevice::nextPaletteVersion()
    {
        static std::atomic<uint64_t> version{0};
        return version.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    const MaterialMapLanes& GraphicsDevice::drawMapLanes()
    {
        const uint64_t version = _material ? _material->uniformsVersion() : 0;
        if (_drawLanesValid && _drawLanesMaterial == _material && _drawLanesMaterialVersion == version &&
            _drawLanesLightMap == _instanceLightMap) {
            return _drawLanes;
        }
        _drawLanes = _material ? _material->packedMapLanes() : MaterialMapLanes{};
        if (_instanceLightMap) {
            Material::packMapLane(_drawLanes, kLightMapTextureSlot, _instanceLightMap);
        }
        _drawLanesMaterial = _material;
        _drawLanesMaterialVersion = version;
        _drawLanesLightMap = _instanceLightMap;
        _drawLanesVersion = Material::nextUniformsVersion();
        _drawLanesValid = true;
        return _drawLanes;
    }

    void GraphicsDevice::beginPrecompilePass(RenderPass* renderPass)
    {
        if (_insideRenderPass || _precompilePass) {
            spdlog::error("beginPrecompilePass inside a render or precompile pass; ignored");
            return;
        }
        _precompilePass = true;
        onBeginPrecompilePass(renderPass);
    }

    void GraphicsDevice::endPrecompilePass()
    {
        if (!_precompilePass) {
            return;
        }
        onEndPrecompilePass();
        _precompilePass = false;
    }

    void GraphicsDevice::frameStart()
    {
        _renderPassIndex = 0;
        _renderVersion++;
        onFrameStart();
    }

    void GraphicsDevice::frameEnd()
    {
        // The frame's indirect slots are spent: the next frame takes them again.
        _indirectDrawNext = 0;
        _indirectDispatchNext = 0;
        ++_indirectFrame;
        ++_framesEnded;

        for (auto* map : _mapsToClear) {
            map->clear();
        }
        _mapsToClear.clear();

        // VISUTWIN_SCREENSHOT capture, resolved once; the backend clears the request once written.
        if (!_screenshotEnvChecked) {
            _screenshotEnvChecked = true;
            if (const char* path = std::getenv("VISUTWIN_SCREENSHOT"); path && *path) {
                _screenshotEnvPath = path;
                if (const char* frame = std::getenv("VISUTWIN_SCREENSHOT_FRAME"); frame && *frame) {
                    _screenshotEnvFrame = std::strtoull(frame, nullptr, 10);
                }
                if (const char* count = std::getenv("VISUTWIN_SCREENSHOT_COUNT"); count && *count) {
                    _screenshotEnvCount = std::max<uint64_t>(std::strtoull(count, nullptr, 10), 1);
                }
                if (const char* time = std::getenv("VISUTWIN_SCREENSHOT_TIME"); time && *time) {
                    _screenshotEnvTime = std::strtod(time, nullptr);
                }
                spdlog::info("Screenshot armed: '{}' at frame {} x{}{}", _screenshotEnvPath,
                    _screenshotEnvFrame, _screenshotEnvCount,
                    _screenshotEnvTime >= 0.0 ? " (by time: " + std::to_string(_screenshotEnvTime) + " s)" : "");
            }
        }
        ++_frameCounter;
        if (!_firstFrameSeen) {
            _firstFrameSeen = true;
            _firstFrameTime = std::chrono::steady_clock::now();
        }
        const bool armedNow = _screenshotEnvTime >= 0.0
            ? std::chrono::duration<double>(std::chrono::steady_clock::now() - _firstFrameTime).count() >= _screenshotEnvTime
            : _frameCounter >= _screenshotEnvFrame;
        if (!_screenshotEnvPath.empty() && armedNow) {
            if (_screenshotEnvCount > 1) {
                // A burst: number each frame.
                const size_t dot = _screenshotEnvPath.rfind('.');
                const std::string stem = dot == std::string::npos ? _screenshotEnvPath : _screenshotEnvPath.substr(0, dot);
                const std::string ext = dot == std::string::npos ? std::string() : _screenshotEnvPath.substr(dot);
                requestScreenshot(stem + "_" + std::to_string(_frameCounter) + ext);
            } else {
                requestScreenshot(_screenshotEnvPath);
            }
            if (--_screenshotEnvCount == 0) {
                _screenshotEnvPath.clear();
            }
        }

        onFrameEnd();
    }

    std::shared_ptr<Shader> GraphicsDevice::createShader(const ShaderDefinition& definition,
        const std::string& sourceCode)
    {
        (void)sourceCode;
        return std::make_shared<Shader>(this, definition);
    }

    std::shared_ptr<Shader> GraphicsDevice::createShaderFromCode(const ShaderDefinition& definition,
        const ShaderCode& /*code*/)
    {
        VT_DEVICE_FEATURE_UNSUPPORTED("createShaderFromCode");
        return std::make_shared<Shader>(this, definition);
    }

    bool GraphicsDevice::replaceShaderCode(Shader& target, const ShaderCode& code)
    {
        // A compile thread may be building a pipeline from this shader's current code.
        waitPrecompileIdle();
        const auto fresh = createShaderFromCode(target.definition(), code);
        return fresh && fresh->waitUntilCompiled() && target.adoptCode(*fresh);
    }

    void GraphicsDevice::clearVertexBuffer()
    {
        _vertexBuffers.clear();
    }

    void GraphicsDevice::resizeCanvas(const int width, const int height)
    {
        const float ratio = pixelRatio();
        const int w = static_cast<int>(std::floor(static_cast<float>(width) * ratio));
        const int h = static_cast<int>(std::floor(static_cast<float>(height) * ratio));
        // A zero size (minimised window) keeps the current resolution.
        if (w <= 0 || h <= 0) {
            return;
        }
        const auto size = this->size();
        if (w != size.first || h != size.second) {
            setResolution(w, h);
        }
    }

    void GraphicsDevice::setContactShadowMask(Texture* texture)
    {
        _contactShadowMask = texture;
        _contactShadowLane = texture ? packBindlessLane(texture->bindlessIndex(),
            BindlessSamplers::indexOf(textureSamplerState(*texture, 1.0f))) : 0u;
    }

    void GraphicsDevice::setHiZForwardMap(Texture* texture)
    {
        // Recomputed each time: a pyramid recreated at a freed one's address has another slot.
        _hiZForwardMap = texture;
        _hiZForwardLane = texture ? packBindlessLane(texture->bindlessIndex(),
            BindlessSamplers::indexOf(textureSamplerState(*texture, 1.0f))) : 0u;
    }

    void GraphicsDevice::setAtmosphereLuts(Texture* transmittance, Texture* skyView, Texture* aerial,
        const float aerialDepth, const float metresPerUnit)
    {
        const auto laneOf = [](const Texture* texture) {
            return texture ? packBindlessLane(texture->bindlessIndex(),
                BindlessSamplers::indexOf(textureSamplerState(*texture, 1.0f))) : 0u;
        };
        _atmosphereLutBinding.lanes[0] = laneOf(transmittance);
        _atmosphereLutBinding.lanes[1] = laneOf(skyView);
        _atmosphereLutBinding.lanes[2] = laneOf(aerial);
        _atmosphereLutBinding.aerial[0] = aerialDepth;
        _atmosphereLutBinding.aerial[1] = metresPerUnit;
    }

    void GraphicsDevice::setMaxPixelRatio(const float value)
    {
        if (!(value > 0.0f)) {
            return;
        }
        _maxPixelRatio = value;
        const auto [w, h] = windowSizeInPoints();
        if (w > 0 && h > 0) {
            resizeCanvas(w, h);
        }
    }

    void GraphicsDevice::setVsync(const bool value)
    {
        if (value == _vsync) {
            return;
        }
        _vsync = value;
        onVsyncChanged();
    }

    void GraphicsDevice::update()
    {
        updateClientRect();
    }

    void GraphicsDevice::updateClientRect() {
        auto size = this->size();
        _clientRect.first = size.first;
        _clientRect.second = size.second;
    }

    std::shared_ptr<VertexBuffer> GraphicsDevice::quadVertexBuffer()
    {
        if (_quadVertexBuffer) {
            return _quadVertexBuffer;
        }

        // DEVIATION: the UVs are flipped here (v = 0 at the top) where upstream flips in the
        // shader. One oversized TRIANGLE, not a quad: no diagonal seam in the interpolation.
        static constexpr QuadVertex quadVertices[3] = {
            {{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f,  1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f,  1.0f}},
            {{ 3.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {2.0f,  1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f,  1.0f}},
            {{-1.0f,  3.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, -1.0f}}
        };

        std::vector<uint8_t> data(sizeof(quadVertices));
        std::memcpy(data.data(), quadVertices, sizeof(quadVertices));

        auto format = std::make_shared<VertexFormat>(
            14 * static_cast<int>(sizeof(float)), VertexFormat::standardElements(), true, false);
        VertexBufferOptions options;
        options.usage = BUFFER_STATIC;
        options.data = std::move(data);

        _quadVertexBuffer = createVertexBuffer(format, 3, options);
        return _quadVertexBuffer;
    }

    std::unique_ptr<InstanceCuller> GraphicsDevice::createInstanceCuller()
    {
        if (!supportsCompute()) {
            return nullptr;
        }
        return std::make_unique<ComputeInstanceCuller>(this);
    }

    namespace
    {
        std::shared_ptr<VertexBuffer> indirectArgsBuffer(GraphicsDevice* device, const int stride, const int count)
        {
            auto format = std::make_shared<VertexFormat>(stride, true, false);
            VertexBufferOptions options;
            options.data.assign(static_cast<size_t>(stride) * static_cast<size_t>(count), 0);
            auto buffer = device->createVertexBuffer(format, count, options);
            if (buffer) {
                buffer->markStorageUse();
            }
            return buffer;
        }
    }

    const std::shared_ptr<VertexBuffer>& GraphicsDevice::indirectDrawBuffer()
    {
        if (!_indirectDrawArgs) {
            _indirectDrawArgs = indirectArgsBuffer(this, kIndirectDrawArgsSize, _maxIndirectDrawCount);
        }
        return _indirectDrawArgs;
    }

    const std::shared_ptr<VertexBuffer>& GraphicsDevice::indirectDispatchBuffer()
    {
        if (!_indirectDispatchArgs) {
            _indirectDispatchArgs = indirectArgsBuffer(this, kIndirectDispatchArgsSize, _maxIndirectDispatchCount);
        }
        return _indirectDispatchArgs;
    }

    int GraphicsDevice::getIndirectDrawSlot(const int count)
    {
        if (count < 1 || _indirectDrawNext + count > _maxIndirectDrawCount || !indirectDrawBuffer()) {
            if (!_warnedIndirectDrawSlots) {
                _warnedIndirectDrawSlots = true;
                spdlog::warn("GraphicsDevice: out of indirect draw slots ({} a frame)", _maxIndirectDrawCount);
            }
            return -1;
        }
        const int slot = _indirectDrawNext;
        _indirectDrawNext += count;
        return slot;
    }

    int GraphicsDevice::getIndirectDispatchSlot(const int count)
    {
        if (count < 1 || _indirectDispatchNext + count > _maxIndirectDispatchCount || !indirectDispatchBuffer()) {
            if (!_warnedIndirectDispatchSlots) {
                _warnedIndirectDispatchSlots = true;
                spdlog::warn("GraphicsDevice: out of indirect dispatch slots ({} a frame)",
                    _maxIndirectDispatchCount);
            }
            return -1;
        }
        const int slot = _indirectDispatchNext;
        _indirectDispatchNext += count;
        return slot;
    }
}

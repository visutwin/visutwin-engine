// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.09.2025
//
#include "renderTarget.h"

#include <atomic>

#include <spdlog/spdlog.h>

#include "graphicsDevice.h"
#include "textureUtils.h"

namespace visutwin::canvas
{
    static std::atomic<int> globalRenderTargetId{0};

    RenderTarget::RenderTarget(const RenderTargetOptions& options)
    {
        _id = globalRenderTargetId.fetch_add(1, std::memory_order_relaxed);

        _device = options.colorBuffer ? options.colorBuffer->device() :
                  (!options.colorBuffers.empty() ? options.colorBuffers[0]->device() :
                  (options.depthBuffer ? options.depthBuffer->device() :
                  options.graphicsDevice));

        assert(_device != nullptr && "Failed to obtain the device, colorBuffer nor depthBuffer store it.");

        // Registered so the device's teardown can detach a target that outlives it.
        if (_device) {
            std::lock_guard lock(_device->_liveResourcesMutex);
            _device->_liveRenderTargets.insert(this);
        }

        int maxSamples = _device->maxSamples();
        _samples = std::min(options.samples, maxSamples);

        _colorBuffer = options.colorBuffer;
        if (options.colorBuffer) {
            _colorBuffers = {options.colorBuffer};
        }

        _depthBuffer = options.depthBuffer;

        // Over multisampled textures the sample count is theirs; the resolve buffers are
        // single-sampled.
        const Texture* sampledBuffer = options.colorBuffer ? options.colorBuffer
            : (!options.colorBuffers.empty() ? options.colorBuffers[0] : options.depthBuffer);
        if (sampledBuffer && sampledBuffer->samples() > 1) {
            _multisampledTextures = true;
            _samples = std::min(static_cast<int>(sampledBuffer->samples()), maxSamples);
            _resolveBuffer = options.resolveBuffer;
            _depthResolveBuffer = options.depthResolveBuffer;
            _depthResolveMode = options.depthResolveMode;
            if (_resolveBuffer) {
                _resolveBuffer->setRenderTargetUse(true);
            }
            if (_depthResolveBuffer) {
                _depthResolveBuffer->setRenderTargetUse(true);
            }
        }
        _transientMultisample = options.transientMultisample;
        // Tell the attachments what they are before a backend creates them.
        for (auto* colorBuffer : _colorBuffers) {
            if (colorBuffer) {
                colorBuffer->setRenderTargetUse(true);
            }
        }
        if (_depthBuffer) {
            _depthBuffer->setRenderTargetUse(true);
        }
        _face = options.face;

        if (_depthBuffer) {
            auto format = _depthBuffer->format();
            if (format == PixelFormat::PIXELFORMAT_DEPTH || format == PixelFormat::PIXELFORMAT_DEPTH16) {
                _depth = true;
                _stencil = false;
            } else if (format == PixelFormat::PIXELFORMAT_DEPTHSTENCIL) {
                _depth = true;
                _stencil = true;
            } else if (format == PixelFormat::PIXELFORMAT_R32F && _samples > 1) {
                // An R32F buffer under MSAA is a depth resolve target, filled by a shader.
                _depth = true;
                _stencil = false;
            } else {
                spdlog::warn("Incorrect depthBuffer format. Must be pc.PIXELFORMAT_DEPTH or pc.PIXELFORMAT_DEPTHSTENCIL");
                _depth = false;
                _stencil = false;
            }
        } else {
            _depth = options.depth;
            _stencil = options.stencil;
        }

        if (!options.colorBuffers.empty()) {
            assert((_colorBuffers.empty() || _colorBuffers.size() == 1) &&
                "When constructing RenderTarget and options.colorBuffers is used, options.colorBuffer must not be used.");

            if (_colorBuffers.empty() || _colorBuffers.size() == 1) {
                _colorBuffers = options.colorBuffers;
                _colorBuffer = options.colorBuffers[0];
            }
        }

        // A volume slice renders single-sampled: neither backend resolves into a 3D texture's plane.
        for (const auto* colorBuffer : _colorBuffers) {
            if (colorBuffer && colorBuffer->isVolume() && _samples > 1) {
                spdlog::warn("RenderTarget {}: a volume slice is not multisampled; using 1 sample", options.name);
                _samples = 1;
                break;
            }
        }

        _autoResolve = options.autoResolve;

        _name = options.name;
        if (_name.empty() && _colorBuffer) {
            _name = _colorBuffer->name();
        }
        if (_name.empty() && _depthBuffer) {
            _name = _depthBuffer->name();
        }
        if (_name.empty()) {
            _name = "Untitled";
        }

        _mipLevel = options.mipLevel;
        if (_mipLevel > 0 && _depth) {
            spdlog::error("Rendering to a mipLevel is not supported when render target uses a depth buffer. Ignoring mipLevel " +
                std::to_string(_mipLevel) + " for render target " + _name);
            _mipLevel = 0;
        }

        // Mipmaps unless the target renders into a specific level. DEVIATION: level 0 stands for
        // upstream's `mipLevel === undefined`.
        _mipmaps = (options.mipLevel == 0);

        validateMrt();

        spdlog::trace("Alloc: Id " + std::to_string(_id) + " " + _name + ": " +
            std::to_string(width()) + "x" + std::to_string(height()) +
            " [samples: " + std::to_string(_samples) + "]" +
            (!_colorBuffers.empty() ? "[MRT: " + std::to_string(_colorBuffers.size()) + "]" : "") +
            (_colorBuffer ? "[Color]" : "") +
            (_depth ? "[Depth]" : "") +
            (_stencil ? "[Stencil]" : "") +
            "[Face:" + std::to_string(_face) + "]");
    }

    RenderTarget::~RenderTarget()
    {
        spdlog::trace("DeAlloc: Id " + std::to_string(_id) + " " + _name);

        if (_device) {
            std::lock_guard lock(_device->_liveResourcesMutex);
            _device->_liveRenderTargets.erase(this);
        }
    }

    void RenderTarget::detachFromDevice()
    {
        // detachResources already took the registry entry. Attachments go first, while the
        // device can still free them.
        destroyFrameBuffers();
        _device = nullptr;
    }

    int RenderTarget::width() const
    {
        auto width = _colorBuffer != nullptr ? _colorBuffer->width() : _depthBuffer != nullptr ? _depthBuffer->width() :
            (_device ? _device->size().first : 0);
        if (_mipLevel > 0) {
            width = TextureUtils::calcLevelDimension(width, _mipLevel);
        }
        return width;
    }

    int RenderTarget::height() const
    {
        int height = _colorBuffer ? _colorBuffer->height() : (_depthBuffer ? _depthBuffer->height() :
            (_device ? _device->size().second : 0));
        if (_mipLevel > 0) {
            height = TextureUtils::calcLevelDimension(height, _mipLevel);
        }
        return height;
    }

    void RenderTarget::resize(int width, int height)
    {
        if (!_device) {
            return;
        }
        if (this->width() != width || this->height() != height) {
            if (_mipLevel > 0) {
                spdlog::warn("Only a render target rendering to mipLevel 0 can be resized, ignoring.");
                return;
            }

            destroyFrameBuffers();
            if (_device->renderTarget().get() == this) {
                _device->setRenderTarget(nullptr);
            }

            if (_depthBuffer) {
                _depthBuffer->resize(width, height);
            }
            for (auto* colorBuffer : _colorBuffers) {
                if (colorBuffer) {
                    colorBuffer->resize(width, height);
                }
            }
            if (_resolveBuffer) {
                _resolveBuffer->resize(width, height);
            }
            if (_depthResolveBuffer) {
                _depthResolveBuffer->resize(width, height);
            }

            validateMrt();
            createFrameBuffers();
        }
    }

    void RenderTarget::refreshAttachments()
    {
        if (!_device || _mipLevel > 0) {
            return;
        }
        destroyFrameBuffers();
        if (_device->renderTarget().get() == this) {
            _device->setRenderTarget(nullptr);
        }
        validateMrt();
        createFrameBuffers();
    }

    Texture* RenderTarget::getColorBuffer(size_t index) const
    {
        if (index < _colorBuffers.size()) {
            return _colorBuffers[index];
        }
        return nullptr;
    }

    void RenderTarget::validateMrt()
    {
#ifndef NDEBUG
        if (!_colorBuffers.empty()) {
            const uint32_t width = _colorBuffers[0]->width();
            const uint32_t height = _colorBuffers[0]->height();
            bool cubemap = _colorBuffers[0]->isCubemap();
            bool volume = _colorBuffers[0]->isVolume();

            for (size_t i = 1; i < _colorBuffers.size(); i++) {
                Texture* colorBuffer = _colorBuffers[i];
                assert(colorBuffer->width() == width && "All render target color buffers must have the same width");
                assert(colorBuffer->height() == height &&
                    "All render target color buffers must have the same height");
                assert(colorBuffer->isCubemap() == cubemap &&
                    "All render target color buffers must have the same cubemap setting");
                assert(colorBuffer->isVolume() == volume &&
                    "All render target color buffers must have the same volume setting");
            }
        }
#endif
    }
}

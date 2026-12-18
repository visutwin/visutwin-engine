// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.11.2026
//
// MetalGraphicsDevice: the frame (pacing, drawable, present) and the open command buffer.
#include <cmath>
#include "metalGraphicsDevice.h"
#include "platform/graphics/bindlessTable.h"

#include "platform/graphics/textureSamplerState.h"
#include "platform/graphics/runLoopWait.h"
#include <typeinfo>

#include <algorithm>
#include <atomic>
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
    namespace
    {
        // A buffer the system failed drew nothing. After a GPU hang (a shader that ran too long)
        // the recovery discards what is in flight and then ignores the process's buffers for a
        // while, which shows as black frames.
        void reportFailedCommandBuffer(MTL::CommandBuffer* buffer)
        {
            if (buffer->status() != MTL::CommandBufferStatusError) {
                return;
            }
            static std::atomic<uint64_t> failures{0};
            const uint64_t count = failures.fetch_add(1, std::memory_order_relaxed) + 1;
            // The first few, then every 256th: a recovery fails hundreds in a row.
            if (count > 4 && count % 256 != 0) {
                return;
            }
            const NS::Error* error = buffer->error();
            const NS::String* text = error ? error->localizedDescription() : nullptr;
            spdlog::error("Metal command buffer failed and its passes were dropped ({} so far): {}", count,
                text ? text->utf8String() : "no description");
        }
    }

    void MetalGraphicsDevice::onFrameStart()
    {
        if (!_metalLayer) {
            return;
        }

        // Drained in onFrameEnd, not at the next frame start: a delegate-driven host's outer
        // pool pops a nested pool when its callback returns.
        _framePool = NS::AutoreleasePool::alloc()->init();
        _insideFrame = true;
        _frameEverStarted = true;

        // Wait for the frame kMaxInflightFrames back (unless waitForNextFrame already did), then
        // advance the rings onto its region.
        if (!_frameSlotTaken) {
            waitServicingRunLoop([this] { _frameGate.waitForFrame(); });
        }
        _frameSlotTaken = false;
        deliverReadbacks();
        _transformRing->beginFrame();
        _uniformRing->beginFrame();
        _paletteRing->beginFrame();
        _pendingPaletteOffset = SIZE_MAX;
        _bindlessFrameSlot = (_bindlessFrameSlot + 1) % _bindlessFrameBuffers.size();
        _bindlessCommittedThisFrame = false;
        syncBindlessTable();
        // The cluster buffer sets advance with the rings.
        _clusterFrameSlot = (_clusterFrameSlot + 1) % _clusterBufferSets.size();
        _clusterSetsUsed = 0;
        _clusterLastLightData = nullptr;
        _clusterLastCellData = nullptr;
        // A pass that starts before this frame binds a grid gets the stand-ins, not the
        // pair last frame bound.
        _clusterBuffersSet = false;
        // After beginFrame, which is where a ring that overflowed last frame grows.
        setBackendBufferVram(_transformRing->totalSize() + _uniformRing->totalSize() + _paletteRing->totalSize(),
            clusterBufferVram());

        if (_metalGpuProfiler) {
            _metalGpuProfiler->beginFrame(renderVersion());
        }

        _frameDrawable = nullptr;

        const auto [w, h] = size();
        const CGSize drawableSize = _metalLayer->drawableSize();
        if (static_cast<int>(drawableSize.width) != w || static_cast<int>(drawableSize.height) != h) {
            _metalLayer->setDrawableSize(CGSize{static_cast<CGFloat>(w), static_cast<CGFloat>(h)});
        }

        // waitForNextFrame's drawable becomes this frame's, unless a resize made it the wrong size.
        if (_preparedDrawable) {
            const MTL::Texture* texture = _preparedDrawable->texture();
            if (texture && static_cast<int>(texture->width()) == w && static_cast<int>(texture->height()) == h) {
                _frameDrawable = _preparedDrawable;
                _frameDrawable->autorelease();
            } else {
                _preparedDrawable->release();
            }
            _preparedDrawable = nullptr;
        }
    }

    void MetalGraphicsDevice::waitForNextFrame()
    {
        if (!_metalLayer || _insideFrame) {
            return;
        }
        const bool takeSlot = !_frameSlotTaken;
        const bool takeDrawable = !_preparedDrawable;
        if (!takeSlot && !takeDrawable) {
            return;
        }
        // The drawable is acquired at the size the frame will render.
        if (takeDrawable) {
            const auto [w, h] = size();
            const CGSize drawableSize = _metalLayer->drawableSize();
            if (static_cast<int>(drawableSize.width) != w || static_cast<int>(drawableSize.height) != h) {
                _metalLayer->setDrawableSize(CGSize{static_cast<CGFloat>(w), static_cast<CGFloat>(h)});
            }
        }
        // The slot first (which frees a drawable), then the drawable, both with the run loop
        // serviced (runLoopWait.h).
        CA::MetalDrawable* acquired = nullptr;
        waitServicingRunLoop([&] {
            if (takeSlot) {
                _frameGate.waitForFrame();
            }
            if (takeDrawable) {
                NS::AutoreleasePool* pool = NS::AutoreleasePool::alloc()->init();
                if (CA::MetalDrawable* drawable = _metalLayer->nextDrawable()) {
                    acquired = drawable->retain();
                }
                pool->release();
            }
        });
        _frameSlotTaken = true;
        if (takeDrawable) {
            _preparedDrawable = acquired;
        }
    }

    void MetalGraphicsDevice::captureDrawable(CA::MetalDrawable* drawable)
    {
        MTL::Texture* source = drawable ? drawable->texture() : nullptr;
        if (!source || !_commandQueue) {
            _pendingScreenshotPath.clear();
            return;
        }

        const NS::UInteger width = source->width();
        const NS::UInteger height = source->height();

        // The drawable is private storage, so it is read through Texture::read's staging helper.
        const bool half = source->pixelFormat() == MTL::PixelFormatRGBA16Float;
        const NS::UInteger rowPitch = width * 4;
        std::vector<uint8_t> pixels(static_cast<size_t>(rowPitch) * height);
        const gpu::TextureReadRegion region{0, 0, static_cast<uint32_t>(width),
            static_cast<uint32_t>(height), 0, 0};
        std::vector<uint8_t> raw(half ? pixels.size() * 2 : 0);
        if (!gpu::readMetalTexture(_device, _commandQueue, source, region, half ? 8 : 4,
                half ? raw.data() : pixels.data(), half ? raw.size() : pixels.size())) {
            _pendingScreenshotPath.clear();
            return;
        }
        if (half) {
            // HDR: already gamma-encoded extended sRGB; the PNG keeps the SDR range.
            screenshotFromHalfFloat(reinterpret_cast<const uint16_t*>(raw.data()), pixels.data(), width * height);
        }

        // The drawable is BGRA8; PNG wants RGBA.
        const bool swap = source->pixelFormat() == MTL::PixelFormatBGRA8Unorm
            || source->pixelFormat() == MTL::PixelFormatBGRA8Unorm_sRGB;
        writeScreenshotPng(_pendingScreenshotPath, static_cast<uint32_t>(width),
            static_cast<uint32_t>(height), static_cast<uint32_t>(rowPitch),
            pixels.data(), swap);
        _pendingScreenshotPath.clear();
    }

    void MetalGraphicsDevice::onFrameEnd()
    {
        // Before the frame's last buffer, so the copy is ordered ahead of the present (a presented
        // drawable may be recycled).
        if (screenshotPending() && _frameDrawable) {
            flushCommands();
            captureDrawable(_frameDrawable);
        }

        // The frame's last buffer carries the gate's release and the present. One is committed
        // every frame, drawable or not, or the frame gate blocks for good.
        auto* endBuffer = openCommandBuffer();
        if (endBuffer) {
            encodeReadbacks(endBuffer);
            _frameGate.releaseFrameOnCompletion(endBuffer);

            if (_frameDrawable) {
                // Present on COMPLETION, not presentDrawable() (on scheduling): with a frame split
                // over several buffers, direct-to-display can scan out a partial drawable.
                CA::MetalDrawable* presentedDrawable = _frameDrawable;
                presentedDrawable->retain();
                endBuffer->addCompletedHandler([presentedDrawable](MTL::CommandBuffer*) {
                    presentedDrawable->present();
                    presentedDrawable->release();
                });
            }
            flushCommands();
        } else {
            // Balance the gate's wait anyway, or a later frame deadlocks.
            spdlog::error("Failed to allocate end-of-frame Metal command buffer");
            _frameGate.releaseFrameOnCompletion(nullptr);
        }

        _insideFrame = false;

        // Autoreleased: must not outlive the pool drained below.
        _frameDrawable = nullptr;

        if (_framePool) {
            _framePool->release();
            _framePool = nullptr;
        }
    }


    void MetalGraphicsDevice::beginOfflineWork()
    {
        ++_envBatchDepth;
    }

    void MetalGraphicsDevice::endOfflineWork()
    {
        if (_envBatchDepth > 0 && --_envBatchDepth > 0) {
            return;  // inner scope of a nested batch
        }
        if (_insideFrame) {
            return;  // submitted with the frame
        }
        if (!_frameEverStarted) {
            // Before the first frame the per-draw rings write region 0, which frame 0 reuses:
            // wait for the bake, then start the region over. Load time only.
            MTL::CommandBuffer* buffer = _openCommandBuffer ? _openCommandBuffer->retain() : nullptr;
            flushCommands();
            if (buffer) {
                buffer->waitUntilCompleted();
                buffer->release();
            }
            _transformRing->resetBeforeFirstFrame();
            _uniformRing->resetBeforeFirstFrame();
            _paletteRing->resetBeforeFirstFrame();
            return;
        }
        // Never waited on once frames run: later work on the same queue reads the result.
        flushCommands();
    }

    MTL::CommandBuffer* MetalGraphicsDevice::openCommandBuffer()
    {
        if (!_commandQueue || _renderPassEncoder) {
            return nullptr;
        }
        if (!_openCommandBuffer) {
            // Retained: it may outlive the pool it was made in.
            _openCommandBuffer = _commandQueue->commandBuffer();
            if (_openCommandBuffer) {
                _openCommandBuffer->retain();
            }
            _openBufferDraws = 0;
            _openBufferVertices = 0;
        }
        return _openCommandBuffer;
    }

    bool MetalGraphicsDevice::flushCommands()
    {
        if (_renderPassEncoder) {
            return false;
        }
        if (_openCommandBuffer) {
            _openCommandBuffer->addCompletedHandler(&reportFailedCommandBuffer);
            _openCommandBuffer->commit();
            _openCommandBuffer->release();
            _openCommandBuffer = nullptr;
        }
        return true;
    }
}

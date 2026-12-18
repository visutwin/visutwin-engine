// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.02.2026
//
#pragma once

#include <Metal/Metal.hpp>
#include "metalFrameGate.h"
#include "core/math/scalar.h"
#include "platform/graphics/frameCounters.h"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cassert>
#include <cstring>
#include <vector>

namespace visutwin::canvas
{
    /**
     * Per-frame ring of fixed-size per-draw uniform slots, one region per frame in flight. It grows
     * mid-frame into a new buffer, so a caller binds an offset against buffer() and re-binds the
     * BUFFER when buffer() changed. AGENTS.md, "The per-draw uniform rings GROW".
     */
    class MetalUniformRingBuffer
    {
    public:
        static constexpr int kMaxInflightFrames = MetalFrameGate::kMaxInflightFrames;
        static constexpr size_t kAlignment = 256; // Metal constant buffer offset alignment

        /**
         * @param maxDrawsPerFrame Starting capacity per frame, not a limit.
         * @param uniformStructSize Size of the largest uniform struct this ring will hold.
         */
        MetalUniformRingBuffer(MTL::Device* device, size_t maxDrawsPerFrame,
                               size_t uniformStructSize, const char* label = "UniformRing")
            : _device(device), _label(label)
        {
            _alignedSlotSize = alignUp(uniformStructSize, kAlignment);
            allocateBuffer(std::max<size_t>(maxDrawsPerFrame, 1));
        }

        ~MetalUniformRingBuffer()
        {
            for (const auto& retired : _retired) {
                retired.buffer->release();
            }
            if (_buffer) {
                _buffer->release();
                _buffer = nullptr;
            }
        }

        MetalUniformRingBuffer(const MetalUniformRingBuffer&) = delete;
        MetalUniformRingBuffer& operator=(const MetalUniformRingBuffer&) = delete;
        MetalUniformRingBuffer(MetalUniformRingBuffer&&) = delete;
        MetalUniformRingBuffer& operator=(MetalUniformRingBuffer&&) = delete;

        /// At frame start, after MetalFrameGate::waitForFrame() and before any allocate().
        void beginFrame()
        {
            // A buffer retired kMaxInflightFrames frame starts ago is read by nothing.
            std::erase_if(_retired, [](Retired& retired) {
                if (--retired.framesLeft > 0) {
                    return false;
                }
                retired.buffer->release();
                return true;
            });
            _frameIndex = (_frameIndex + 1) % kMaxInflightFrames;
            _drawCount = 0;
            _frameDraws = 0;
        }

        /// Copies one draw's uniforms (at most alignedSlotSize bytes) in; returns the offset into
        /// buffer() as it is AFTER the call.
        [[nodiscard]] size_t allocate(const void* data, size_t dataSize)
        {
            assert(data != nullptr);
            assert(dataSize <= _alignedSlotSize && "Data exceeds aligned slot size");
            if (_drawCount >= _maxDrawsPerFrame) [[unlikely]] {
                grow();
            }
            if (!_basePtr) {
                return 0;
            }

            const size_t offset = regionIndex() * _regionSize + _drawCount * _alignedSlotSize;
            std::memcpy(_basePtr + offset, data, std::min(dataSize, _alignedSlotSize));
            ++_drawCount;
            _peakFrameDraws = std::max(_peakFrameDraws, ++_frameDraws);
            return offset;
        }

        /// Load-time work before the first frame writes region 0; once it has COMPLETED, the
        /// device calls this to start the region over. No-op once frames have begun.
        void resetBeforeFirstFrame()
        {
            if (_frameIndex < 0) {
                _drawCount = 0;
                _frameDraws = 0;
            }
        }

        [[nodiscard]] UniformRingStats stats() const
        {
            return {_regionSize, _frameDraws * _alignedSlotSize, _peakFrameDraws * _alignedSlotSize, _growths, 0};
        }

        [[nodiscard]] MTL::Buffer* buffer() const { return _buffer; }
        [[nodiscard]] size_t alignedSlotSize() const { return _alignedSlotSize; }
        [[nodiscard]] size_t currentDrawCount() const { return _drawCount; }
        [[nodiscard]] size_t maxDrawsPerFrame() const { return _maxDrawsPerFrame; }
        /// The current buffer plus any retired one frames in flight may still read.
        [[nodiscard]] size_t totalSize() const
        {
            size_t total = _totalSize;
            for (const auto& retired : _retired) {
                total += retired.buffer->length();
            }
            return total;
        }

    private:
        struct Retired
        {
            MTL::Buffer* buffer;
            int framesLeft;
        };

        // Region 0 until the first beginFrame() advances the cursor onto it.
        [[nodiscard]] size_t regionIndex() const { return _frameIndex < 0 ? 0 : static_cast<size_t>(_frameIndex); }

        void allocateBuffer(const size_t maxDrawsPerFrame)
        {
            _maxDrawsPerFrame = maxDrawsPerFrame;
            _regionSize = maxDrawsPerFrame * _alignedSlotSize;
            _totalSize = kMaxInflightFrames * _regionSize;
            _buffer = _device ? _device->newBuffer(_totalSize, MTL::ResourceStorageModeShared) : nullptr;
            _basePtr = nullptr;
            if (_buffer) {
                _buffer->setLabel(NS::String::string(_label, NS::UTF8StringEncoding));
                _basePtr = static_cast<uint8_t*>(_buffer->contents());
            }
        }

        /// Doubles the capacity mid-frame. Draws encoded so far still read the old buffer, so it
        /// is retired, not freed.
        void grow()
        {
            const size_t previous = _maxDrawsPerFrame;
            if (_buffer) {
                _retired.push_back({_buffer, kMaxInflightFrames});
            }
            allocateBuffer(previous * 2);
            _drawCount = 0;
            ++_growths;
            spdlog::debug("{}: grown from {} to {} slots a frame ({} KB)", _label, previous,
                _maxDrawsPerFrame, _totalSize / 1024);
        }

        MTL::Device* _device = nullptr;
        const char* _label = "UniformRing";
        MTL::Buffer* _buffer = nullptr;
        uint8_t* _basePtr = nullptr;
        std::vector<Retired> _retired;

        // Slots taken this frame, across a mid-frame growth (which restarts _drawCount).
        size_t _frameDraws = 0;
        size_t _peakFrameDraws = 0;
        uint32_t _growths = 0;

        size_t _alignedSlotSize = 0;
        size_t _regionSize = 0;
        size_t _totalSize = 0;
        size_t _maxDrawsPerFrame = 0;

        int _frameIndex = -1; // -1 until the first beginFrame()
        size_t _drawCount = 0;
    };
}

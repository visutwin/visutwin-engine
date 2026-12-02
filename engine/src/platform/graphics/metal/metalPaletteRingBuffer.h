// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.03.2026
//
// Per-frame ring of bump-allocated matrix palettes (dynamic batches and skinning), one copy per
// palette version a frame, grown at a frame boundary. AGENTS.md, "A matrix palette is uploaded
// once a FRAME".
//
#pragma once

#include <Metal/Metal.hpp>
#include "metalFrameGate.h"
#include <cassert>
#include <cstring>

#include "platform/graphics/paletteFrameAllocator.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    class MetalPaletteRingBuffer
    {
    public:
        static constexpr int kMaxInflightFrames = MetalFrameGate::kMaxInflightFrames;
        static constexpr size_t kAlignment = 256;          // Metal constant buffer offset alignment
        // Starting size of a frame region, not a limit: a frame that asks for more grows the ring.
        static constexpr size_t kInitialRegionSize = 256 * 1024;

        MetalPaletteRingBuffer(MTL::Device* device, MetalFrameGate& gate, const char* label = "PaletteRing")
            : _device(device), _label(label), _gate(gate), _frame(kInitialRegionSize, kAlignment)
        {
            allocateBuffer(kInitialRegionSize);
        }

        ~MetalPaletteRingBuffer()
        {
            if (_buffer) {
                _buffer->release();
                _buffer = nullptr;
            }
        }

        MetalPaletteRingBuffer(const MetalPaletteRingBuffer&) = delete;
        MetalPaletteRingBuffer& operator=(const MetalPaletteRingBuffer&) = delete;
        MetalPaletteRingBuffer(MetalPaletteRingBuffer&&) = delete;
        MetalPaletteRingBuffer& operator=(MetalPaletteRingBuffer&&) = delete;

        /// At frame start, after MetalFrameGate::waitForFrame() and before any allocate().
        void beginFrame()
        {
            growIfNeeded();
            _frameIndex = (_frameIndex + 1) % kMaxInflightFrames;
            _frame.beginFrame();
        }

        /// As MetalUniformRingBuffer::resetBeforeFirstFrame: load-time work has completed,
        /// so region 0 starts over. No-op once frames have begun.
        void resetBeforeFirstFrame()
        {
            if (_frameIndex < 0) {
                _frame.beginFrame();
            }
        }

        /**
         * Copies a palette into this frame's region and returns its byte offset in buffer().
         *
         * @param contentVersion Nonzero: every draw of the frame with this version gets the one
         *        copy (GraphicsDevice::nextPaletteVersion). 0 is never shared.
         * @return SIZE_MAX when it does not fit; the demand is counted and the ring grows at the
         *         next frame boundary.
         */
        [[nodiscard]] size_t allocate(const void* data, const size_t size, const uint64_t contentVersion = 0)
        {
            assert(data != nullptr);
            assert(size > 0);

            if (!_basePtr || !data || size == 0) {
                return SIZE_MAX;
            }

            const auto allocation = _frame.allocate(size, contentVersion);
            if (!allocation.offset) {
                return SIZE_MAX;
            }

            // Region 0 before the first beginFrame().
            const size_t region = _frameIndex < 0 ? 0 : static_cast<size_t>(_frameIndex);
            const size_t absoluteOffset = region * _frame.regionSize() + *allocation.offset;
            if (allocation.isNew) {
                std::memcpy(_basePtr + absoluteOffset, data, size);
            }
            return absoluteOffset;
        }

        [[nodiscard]] MTL::Buffer* buffer() const { return _buffer; }
        [[nodiscard]] size_t writeOffset() const { return _frame.writeOffset(); }
        [[nodiscard]] size_t totalSize() const { return _totalSize; }

    private:
        void allocateBuffer(const size_t regionSize)
        {
            _totalSize = kMaxInflightFrames * regionSize;
            if (_buffer) {
                _buffer->release();
                _buffer = nullptr;
                _basePtr = nullptr;
            }
            _buffer = _device ? _device->newBuffer(_totalSize, MTL::ResourceStorageModeShared) : nullptr;
            if (_buffer) {
                _buffer->setLabel(NS::String::string(_label, NS::UTF8StringEncoding));
                _basePtr = static_cast<uint8_t*>(_buffer->contents());
            }
        }

        /// Reallocates to fit what the previous frame asked for, behind a drain: offsets are bound
        /// against the buffer bound when the pass began, so it is replaced only with nothing in flight.
        void growIfNeeded()
        {
            if (!_frame.overflowed()) {
                return;
            }
            const size_t requested = _frame.requestedBytes();
            const size_t previous = _frame.regionSize();
            const size_t wanted = _frame.wantedRegionSize();

            _gate.withOtherFramesDrained([&] {
                allocateBuffer(wanted);
                _frame.setRegionSize(wanted);
            });

            spdlog::warn("{}: {} KB of matrix palettes requested in a frame but only {} KB fit; the "
                         "excess draws kept the palette bound before them for that frame. Grown to "
                         "{} KB a frame; the next frame is correct.",
                         _label, requested / 1024, previous / 1024, wanted / 1024);
            _frameIndex = -1;   // the region cursor restarts against the new buffer
        }

        MTL::Device* _device = nullptr;
        const char* _label = "PaletteRing";
        MTL::Buffer* _buffer = nullptr;
        uint8_t* _basePtr = nullptr;
        MetalFrameGate& _gate;

        size_t _totalSize = 0;
        int _frameIndex = -1;   // -1 until the first beginFrame()
        PaletteFrameAllocator _frame;
    };
}

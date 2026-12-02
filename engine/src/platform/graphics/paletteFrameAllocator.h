// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.10.2026
//
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

namespace visutwin::canvas
{
    /**
     * One frame's region of a matrix-palette ring: decides the offsets (the ring copies the bytes),
     * so the policy is testable without a device. A palette with a nonzero version is uploaded
     * once a frame and shared by every draw naming it; version 0 is never shared. A frame asking
     * for more than fits is counted in full, and wantedRegionSize() is what the owner reallocates
     * to at the next frame boundary.
     */
    class PaletteFrameAllocator
    {
    public:
        struct Allocation
        {
            // Nothing when the palette did not fit.
            std::optional<size_t> offset;
            // The caller copies the bytes: a first use that fitted.
            bool isNew = false;
        };

        PaletteFrameAllocator(const size_t regionSize, const size_t alignment)
            : _regionSize(regionSize), _alignment(alignment)
        {
        }

        void beginFrame()
        {
            _writeOffset = 0;
            _requestedBytes = 0;
            _shared.clear();
        }

        Allocation allocate(const size_t size, const uint64_t contentVersion)
        {
            if (contentVersion != 0) {
                if (const auto found = _shared.find(contentVersion); found != _shared.end()) {
                    // Also when it did not fit: counted once, on its first use.
                    return {found->second, false};
                }
            }

            const size_t alignedSize = alignUp(size);
            _requestedBytes += alignedSize;

            Allocation result;
            if (_writeOffset + alignedSize <= _regionSize) {
                result.offset = _writeOffset;
                result.isNew = true;
                _writeOffset += alignedSize;
            }
            if (contentVersion != 0) {
                _shared.emplace(contentVersion, result.offset);
            }
            return result;
        }

        /// Whether this frame asked for more than the region holds.
        [[nodiscard]] bool overflowed() const { return _requestedBytes > _regionSize; }

        /// Including what did not fit.
        [[nodiscard]] size_t requestedBytes() const { return _requestedBytes; }

        /// At least double, so a growing scene does not reallocate every frame.
        [[nodiscard]] size_t wantedRegionSize() const
        {
            return std::max(alignUp(_requestedBytes), _regionSize * 2);
        }

        /// The frame in progress starts over against the new size.
        void setRegionSize(const size_t regionSize)
        {
            _regionSize = regionSize;
            beginFrame();
        }

        [[nodiscard]] size_t regionSize() const { return _regionSize; }
        [[nodiscard]] size_t writeOffset() const { return _writeOffset; }

    private:
        [[nodiscard]] size_t alignUp(const size_t value) const
        {
            return (value + _alignment - 1) / _alignment * _alignment;
        }

        size_t _regionSize;
        size_t _alignment;
        size_t _writeOffset = 0;
        size_t _requestedBytes = 0;
        // Content version -> this frame's offset (nothing for one that did not fit).
        std::unordered_map<uint64_t, std::optional<size_t>> _shared;
    };
}

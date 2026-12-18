// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.11.2026
//
// Process-wide counters bumped by every change the mesh-instance cull sweep or the forward draw
// sort reads; a (camera, layer) cull set and its draw order are reused while its layer's stamp
// is unchanged. A writer that skips the bump leaves a camera drawing a stale set for good
// (AGENTS.md lists the writers).
//
// bump() moves every layer's stamp. bumpLayers() moves only the named layers': a node moving
// names the layers whose sets read it, so the sets of the other layers are kept.

#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <cstdint>

namespace visutwin::canvas
{
    class CullVersion
    {
    public:
        /// Moved by every bump of either kind. Never 0.
        static uint64_t current() noexcept { return _counter.load(std::memory_order_relaxed); }

        /// Moved by bump() alone: everything but a node moving. Never 0.
        static uint64_t structure() noexcept { return _all.load(std::memory_order_relaxed); }

        /// The stamp of a cull set of this layer. Never 0, so a set stamped 0 never matches.
        static uint64_t forLayer(const int layerId) noexcept
        {
            return _all.load(std::memory_order_relaxed) + _slots[slotOf(layerId)].load(std::memory_order_relaxed);
        }

        /// The layer's bit in a bumpLayers() mask. Layers may share one, which only costs reuse.
        static uint64_t layerBit(const int layerId) noexcept { return uint64_t{1} << slotOf(layerId); }

        /// Moves every layer's stamp.
        static void bump() noexcept
        {
            _counter.fetch_add(1, std::memory_order_relaxed);
            _all.fetch_add(1, std::memory_order_relaxed);
        }

        /// Moves the stamps of the layers in `layerBits`; every layer's when it is empty (the
        /// layers are not known). Cheap enough for a node's dirty path.
        static void bumpLayers(uint64_t layerBits) noexcept
        {
            if (layerBits == 0) {
                bump();
                return;
            }
            _counter.fetch_add(1, std::memory_order_relaxed);
            for (; layerBits != 0; layerBits &= layerBits - 1) {
                _slots[static_cast<size_t>(std::countr_zero(layerBits))].fetch_add(1, std::memory_order_relaxed);
            }
        }

    private:
        static size_t slotOf(const int layerId) noexcept { return static_cast<uint32_t>(layerId) & 63u; }

        static inline std::atomic<uint64_t> _counter{1};
        static inline std::atomic<uint64_t> _all{1};
        static inline std::array<std::atomic<uint64_t>, 64> _slots{};
    };
}

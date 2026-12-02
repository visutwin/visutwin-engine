// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.11.2026
//
// A process-wide counter bumped by every change the mesh-instance cull sweep or the forward draw
// sort reads; a (camera, layer) cull set and its draw order are reused while it is unchanged.
// A writer that skips the bump leaves a camera drawing a stale set for good (AGENTS.md lists
// the writers).

#pragma once

#include <atomic>
#include <cstdint>

namespace visutwin::canvas
{
    class CullVersion
    {
    public:
        /// The current value. Never 0, so a set stamped 0 never matches.
        static uint64_t current() noexcept { return _counter.load(std::memory_order_relaxed); }

        /// Moves the value on. Cheap enough for a node's dirty path.
        static void bump() noexcept { _counter.fetch_add(1, std::memory_order_relaxed); }

    private:
        static inline std::atomic<uint64_t> _counter{1};
    };
}

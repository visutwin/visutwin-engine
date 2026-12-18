// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include <core/math/vector3.h>

namespace visutwin::canvas
{
    class GSplatSortPool;

    /**
     * Background depth sorter for Gaussian splats. Every sorter of the process shares one pool
     * of at most maxThreads() threads, which exists while any sorter does; a sorter with a new
     * camera waits its turn there, and its latest camera replaces one not yet sorted.
     *
     * Counting sort over projected distances, with a chunk histogram spending key bits where
     * the splats are. DEVIATION: the order is farthest first and splats behind the camera are
     * trimmed via the instance count, so the vertex stage indexes `order[instance]` directly.
     */
    class GSplatSorter
    {
    public:
        /**
         * `centers` holds xyz per splat in model space and is read in place, from the worker
         * thread too: `owner` keeps it alive, and nothing may write it while the sorter lives.
         */
        GSplatSorter(std::span<const float> centers, std::shared_ptr<const void> owner);
        ~GSplatSorter();

        /** Post the latest camera (in splat model space); wakes the worker. */
        void setCamera(const Vector3& position, const Vector3& direction);

        /**
         * Fetches the newest result if ready: one index per splat, farthest first;
         * `outVisibleCount` excludes splats behind the camera. False when nothing new.
         */
        bool fetchResult(std::vector<uint32_t>& outOrder, uint32_t& outVisibleCount);

        /// The most threads the pool starts, however many sorters there are.
        static int maxThreads();
        /// Threads the pool has running now; 0 with no sorter alive.
        static int liveThreads();

    private:
        friend class GSplatSortPool;

        /// On a pool thread: sorts for the pending camera, then queues again if another came in.
        void runPending();
        void sort(const Vector3& position, const Vector3& direction);

        std::shared_ptr<GSplatSortPool> _pool;

        std::shared_ptr<const void> _centersOwner;
        std::span<const float> _centers;
        std::vector<float> _chunks;      // center xyz + radius per 256-splat chunk
        Vector3 _boundMin;
        Vector3 _boundMax;

        std::mutex _mutex;
        std::condition_variable _unscheduled;

        // Request state (guarded by _mutex).
        Vector3 _requestPosition{0.0f};
        Vector3 _requestDirection{0.0f, 0.0f, 1.0f};
        bool _requestPending = false;
        bool _quit = false;
        // In the pool's queue or being sorted; the destructor waits it out.
        bool _scheduled = false;

        // Result state (guarded by _mutex).
        std::vector<uint32_t> _resultOrder;
        uint32_t _resultVisibleCount = 0;
        bool _resultReady = false;

        // Read and written by the one pool thread sorting this sorter at a time.
        Vector3 _lastPosition{1e30f};
        Vector3 _lastDirection{0.0f};
    };
}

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
#include <thread>
#include <vector>

#include <core/math/vector3.h>

namespace visutwin::canvas
{
    /**
     * Background depth sorter for Gaussian splats, on a std::thread.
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

    private:
        void workerLoop();
        void sort(const Vector3& position, const Vector3& direction);

        std::shared_ptr<const void> _centersOwner;
        std::span<const float> _centers;
        std::vector<float> _chunks;      // center xyz + radius per 256-splat chunk
        Vector3 _boundMin;
        Vector3 _boundMax;

        std::thread _worker;
        std::mutex _mutex;
        std::condition_variable _condition;

        // Request state (guarded by _mutex).
        Vector3 _requestPosition{0.0f};
        Vector3 _requestDirection{0.0f, 0.0f, 1.0f};
        bool _requestPending = false;
        bool _quit = false;

        // Result state (guarded by _mutex).
        std::vector<uint32_t> _resultOrder;
        uint32_t _resultVisibleCount = 0;
        bool _resultReady = false;

        // Worker-local scratch.
        std::vector<uint32_t> _distances;
        std::vector<uint32_t> _countBuffer;
        std::vector<uint32_t> _order;
        Vector3 _lastPosition{1e30f};
        Vector3 _lastDirection{0.0f};
    };
}

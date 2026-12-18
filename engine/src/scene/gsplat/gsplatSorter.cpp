// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#include "gsplatSorter.h"
#include "gsplatSortKeys.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <limits>
#include <thread>

namespace visutwin::canvas
{
    namespace
    {
        constexpr int NUM_BINS = GSPLAT_SORT_BINS;
        constexpr int CHUNK_SIZE = 256;
        constexpr int kMaxPoolThreads = 4;

        std::atomic<int> livePoolThreads{0};
    }

    /// The threads every sorter shares. Lock order: a sorter's mutex, then the pool's.
    class GSplatSortPool
    {
    public:
        /// The process's pool, made for the first sorter and destroyed with the last.
        static std::shared_ptr<GSplatSortPool> acquire()
        {
            static std::mutex mutex;
            static std::weak_ptr<GSplatSortPool> shared;
            std::lock_guard lock(mutex);
            auto pool = shared.lock();
            if (!pool) {
                pool = std::make_shared<GSplatSortPool>();
                shared = pool;
            }
            return pool;
        }

        ~GSplatSortPool()
        {
            {
                std::lock_guard lock(_mutex);
                _quit = true;
            }
            _wake.notify_all();
            for (auto& thread : _threads) {
                thread.join();
            }
            livePoolThreads -= static_cast<int>(_threads.size());
        }

        void submit(GSplatSorter* sorter)
        {
            {
                std::lock_guard lock(_mutex);
                _queue.push_back(sorter);
                // A thread per waiting sorter, up to the bound.
                if (_queue.size() > _idle && static_cast<int>(_threads.size()) < GSplatSorter::maxThreads()) {
                    _threads.emplace_back([this] { loop(); });
                    ++livePoolThreads;
                }
            }
            _wake.notify_one();
        }

        /// Takes a waiting sorter out; false when a thread already has it.
        bool cancel(GSplatSorter* sorter)
        {
            std::lock_guard lock(_mutex);
            return std::erase(_queue, sorter) > 0;
        }

    private:
        void loop()
        {
            for (;;) {
                GSplatSorter* sorter = nullptr;
                {
                    std::unique_lock lock(_mutex);
                    ++_idle;
                    _wake.wait(lock, [this] { return !_queue.empty() || _quit; });
                    --_idle;
                    if (_quit) {
                        return;
                    }
                    sorter = _queue.front();
                    _queue.pop_front();
                }
                sorter->runPending();
            }
        }

        std::mutex _mutex;
        std::condition_variable _wake;
        std::deque<GSplatSorter*> _queue;
        std::vector<std::thread> _threads;
        size_t _idle = 0;
        bool _quit = false;
    };

    int GSplatSorter::maxThreads()
    {
        static const int count = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 2, 1,
            kMaxPoolThreads);
        return count;
    }

    int GSplatSorter::liveThreads()
    {
        return livePoolThreads.load();
    }

    GSplatSorter::GSplatSorter(const std::span<const float> centers, std::shared_ptr<const void> owner)
        : _pool(GSplatSortPool::acquire()), _centersOwner(std::move(owner)), _centers(centers)
    {
        // Precompute per-chunk bounding spheres + overall bounds.
        const size_t numVertices = _centers.size() / 3;
        const size_t numChunks = (numVertices + CHUNK_SIZE - 1) / CHUNK_SIZE;
        _chunks.resize(numChunks * 4);

        Vector3 boundMin(std::numeric_limits<float>::max());
        Vector3 boundMax(std::numeric_limits<float>::lowest());

        for (size_t c = 0; c < numChunks; ++c) {
            Vector3 chunkMin(std::numeric_limits<float>::max());
            Vector3 chunkMax(std::numeric_limits<float>::lowest());
            const size_t start = c * CHUNK_SIZE;
            const size_t end = std::min(numVertices, (c + 1) * CHUNK_SIZE);
            for (size_t i = start; i < end; ++i) {
                const Vector3 p = Vector3::load(&_centers[i * 3]);
                chunkMin = Vector3::min(chunkMin, p);
                chunkMax = Vector3::max(chunkMax, p);
            }
            ((chunkMin + chunkMax) * 0.5f).store(&_chunks[c * 4]);
            _chunks[c * 4 + 3] = 0.5f * (chunkMax - chunkMin).length();
            boundMin = Vector3::min(boundMin, chunkMin);
            boundMax = Vector3::max(boundMax, chunkMax);
        }
        _boundMin = boundMin;
        _boundMax = boundMax;
    }

    GSplatSorter::~GSplatSorter()
    {
        std::unique_lock lock(_mutex);
        _quit = true;
        if (_scheduled && _pool->cancel(this)) {
            _scheduled = false;
        }
        // A pool thread that has it finishes its sort first.
        _unscheduled.wait(lock, [this] { return !_scheduled; });
    }

    void GSplatSorter::setCamera(const Vector3& position, const Vector3& direction)
    {
        std::lock_guard lock(_mutex);
        _requestPosition = position;
        _requestDirection = direction;
        _requestPending = true;
        if (!_scheduled) {
            _scheduled = true;
            _pool->submit(this);
        }
    }

    bool GSplatSorter::fetchResult(std::vector<uint32_t>& outOrder, uint32_t& outVisibleCount)
    {
        std::lock_guard lock(_mutex);
        if (!_resultReady) {
            return false;
        }
        outOrder.swap(_resultOrder);
        outVisibleCount = _resultVisibleCount;
        _resultReady = false;
        return true;
    }

    void GSplatSorter::runPending()
    {
        Vector3 position, direction;
        {
            std::lock_guard lock(_mutex);
            if (_quit || !_requestPending) {
                // Nothing of this sorter may be touched once the lock is released.
                _scheduled = false;
                _unscheduled.notify_all();
                return;
            }
            position = _requestPosition;
            direction = _requestDirection;
            _requestPending = false;
        }

        // Skip when the camera barely moved. Per component, not maxComponent(), which would
        // drop a NaN lane: a NaN camera must still reach the sort.
        constexpr float epsilon = 0.001f;
        const Vector3 movedPosition = (position - _lastPosition).abs();
        const Vector3 movedDirection = (direction - _lastDirection).abs();
        const bool moved = !(movedPosition.getX() < epsilon && movedPosition.getY() < epsilon &&
            movedPosition.getZ() < epsilon &&
            movedDirection.getX() < epsilon && movedDirection.getY() < epsilon &&
            movedDirection.getZ() < epsilon);
        if (moved) {
            _lastPosition = position;
            _lastDirection = direction;
            sort(position, direction);
        }

        std::lock_guard lock(_mutex);
        if (_quit || !_requestPending) {
            _scheduled = false;
            _unscheduled.notify_all();
            return;
        }
        // A camera came in meanwhile: to the back of the queue, so the other sorters get a turn.
        _pool->submit(this);
    }

    void GSplatSorter::sort(const Vector3& position, const Vector3& direction)
    {
        const size_t numVertices = _centers.size() / 3;
        if (numVertices == 0) {
            return;
        }

        const float dx = direction.getX(), dy = direction.getY(), dz = direction.getZ();

            // Min/max projected distance over the bound corners: the sums of the per-axis
            // extreme products (the same corner the full sweep finds).
        const Vector3 productMin = _boundMin * direction;
        const Vector3 productMax = _boundMax * direction;
        const Vector3 lowest = Vector3::min(productMax, productMin);
        const Vector3 highest = Vector3::max(productMax, productMin);
        const float minDist = lowest.getX() + lowest.getY() + lowest.getZ();
        const float maxDist = highest.getX() + highest.getY() + highest.getZ();

        const int compareBits = std::max(10, std::min(20,
            static_cast<int>(std::lround(std::log2(std::max(1.0, static_cast<double>(numVertices) / 4.0))))));
        const uint32_t bucketCount = (1u << compareBits) + 1u;

        // Scratch of the pool thread, shared by every sorter it serves.
        static thread_local std::vector<uint32_t> distances;
        static thread_local std::vector<uint32_t> countBuffer;
        static thread_local std::vector<uint32_t> order;
        distances.resize(numVertices);
        countBuffer.assign(bucketCount, 0u);
        order.resize(numVertices);

        const float range = maxDist - minDist;
        if (range < 1e-6f) {
            for (size_t i = 0; i < numVertices; ++i) {
                distances[i] = 0;
            }
            countBuffer[0] = static_cast<uint32_t>(numVertices);
        } else {
            // Coarse histogram over chunks: distribute sort-key bits by density.
            int binCount[NUM_BINS] = {};
            const size_t numChunks = _chunks.size() / 4;
            for (size_t i = 0; i < numChunks; ++i) {
                const float r = _chunks[i * 4 + 3];
                const float d = Vector3::load(&_chunks[i * 4]).dot(direction) - minDist;
                const int binMin = std::max(0, static_cast<int>(std::floor((d - r) * NUM_BINS / range)));
                const int binMax = std::min(NUM_BINS, static_cast<int>(std::ceil((d + r) * NUM_BINS / range)));
                for (int j = binMin; j < binMax; ++j) {
                    binCount[j]++;
                }
            }
            int binTotal = 0;
            for (const int count : binCount) binTotal += count;

            uint32_t binDivider[NUM_BINS];
            uint32_t binBase[NUM_BINS];
            for (int i = 0; i < NUM_BINS; ++i) {
                binDivider[i] = binTotal > 0
                    ? static_cast<uint32_t>(static_cast<double>(binCount[i]) / binTotal * bucketCount) : 0u;
            }
            for (int i = 0; i < NUM_BINS; ++i) {
                binBase[i] = i == 0 ? 0u : binBase[i - 1] + binDivider[i - 1];
            }

            // Depth and key in SIMD (gsplatSortKeys.h); the count is a separate pass, since its
            // scattered writes would keep a combined loop scalar.
            GSplatSortKeyParams keyParams;
            keyParams.dx = dx;
            keyParams.dy = dy;
            keyParams.dz = dz;
            keyParams.minDist = minDist;
            keyParams.invBinRange = static_cast<float>(NUM_BINS) / range;
            keyParams.binBase = binBase;
            keyParams.binDivider = binDivider;
            keyParams.bucketCount = bucketCount;
            computeGSplatSortKeys(_centers.data(), numVertices, keyParams, distances.data());
            for (size_t i = 0; i < numVertices; ++i) {
                countBuffer[distances[i]]++;
            }
        }

        // Prefix sum, then scatter — ascending distance along the view direction.
        for (uint32_t i = 1; i < bucketCount; ++i) {
            countBuffer[i] += countBuffer[i - 1];
        }
        for (size_t i = 0; i < numVertices; ++i) {
            order[--countBuffer[distances[i]]] = static_cast<uint32_t>(i);
        }

        // Splats behind the camera occupy the front of the ascending order.
        const float cameraDist = position.dot(direction);
        const auto distAt = [&](const size_t i) {
            return Vector3::load(&_centers[static_cast<size_t>(order[i]) * 3]).dot(direction) - cameraDist;
        };
        size_t behindCount = 0;
        {
            size_t lo = 0, hi = numVertices;
            while (lo < hi) {
                const size_t mid = (lo + hi) / 2;
                if (distAt(mid) < 0.0f) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            behindCount = lo;
        }

        // Publish reversed (farthest first); visible count trims behind-camera splats.
        {
            std::lock_guard lock(_mutex);
            _resultOrder.resize(numVertices);
            for (size_t i = 0; i < numVertices; ++i) {
                _resultOrder[i] = order[numVertices - 1 - i];
            }
            _resultVisibleCount = static_cast<uint32_t>(numVertices - behindCount);
            _resultReady = true;
        }
    }
}

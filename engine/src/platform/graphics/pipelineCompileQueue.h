// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 17.11.2026
//
// Worker threads building render pipelines for a precompile (Engine::precompile); a draw needing
// one still building waits for its job. Destroying the queue finishes and joins the jobs, which
// the owning cache does before freeing its pipelines.
//
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace visutwin::canvas
{
    class PipelineCompileQueue
    {
    public:
        /// 0: hardware threads less one, clamped to 1-8.
        explicit PipelineCompileQueue(unsigned threads = 0);
        ~PipelineCompileQueue();

        PipelineCompileQueue(const PipelineCompileQueue&) = delete;
        PipelineCompileQueue& operator=(const PipelineCompileQueue&) = delete;

        void submit(std::function<void()> job);

        /// Jobs queued or running.
        [[nodiscard]] int pending() const { return _pending.load(std::memory_order_acquire); }

        /// Blocks until no job is queued or running.
        void waitIdle();

    private:
        void workerLoop();

        unsigned _threadCount;
        std::vector<std::thread> _threads;
        std::deque<std::function<void()>> _jobs;
        std::mutex _mutex;
        std::condition_variable _wake;
        std::condition_variable _idle;
        std::atomic<int> _pending{0};
        bool _stopping = false;
    };
}

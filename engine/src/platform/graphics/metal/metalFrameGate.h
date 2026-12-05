// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
// How far the CPU may run ahead of the GPU on Metal: kMaxInflightFrames frames. Every per-frame
// region (uniform and palette rings, cluster buffers) relies on it: past the gate at frame
// start, the region kMaxInflightFrames frames old is no longer read by the GPU.
//
#pragma once

#include <Metal/Metal.hpp>
#include <dispatch/dispatch.h>

namespace visutwin::canvas
{
    class MetalFrameGate
    {
    public:
        static constexpr int kMaxInflightFrames = 3;

        MetalFrameGate() : _semaphore(dispatch_semaphore_create(kMaxInflightFrames)) {}
        ~MetalFrameGate()
        {
            if (_semaphore) {
                dispatch_release(_semaphore);
            }
        }

        MetalFrameGate(const MetalFrameGate&) = delete;
        MetalFrameGate& operator=(const MetalFrameGate&) = delete;

        /// Blocks until every in-flight frame has completed, then restores all permits.
        void drainAllFrames()
        {
            for (int i = 0; i < kMaxInflightFrames; ++i) {
                dispatch_semaphore_wait(_semaphore, DISPATCH_TIME_FOREVER);
            }
            for (int i = 0; i < kMaxInflightFrames; ++i) {
                dispatch_semaphore_signal(_semaphore);
            }
        }

        /// Frame start: blocks until the frame kMaxInflightFrames back has completed.
        void waitForFrame() { dispatch_semaphore_wait(_semaphore, DISPATCH_TIME_FOREVER); }

        /// Frame end: the slot comes back when `commandBuffer` (the frame's LAST) completes, or at
        /// once when there is none, so a frame without a command buffer cannot deadlock.
        void releaseFrameOnCompletion(MTL::CommandBuffer* commandBuffer)
        {
            dispatch_semaphore_t semaphore = _semaphore;
            if (!commandBuffer) {
                dispatch_semaphore_signal(semaphore);
                return;
            }
            commandBuffer->addCompletedHandler(^(MTL::CommandBuffer*) {
                dispatch_semaphore_signal(semaphore);
            });
        }

        /// Runs `work` with no frame in flight but the caller's, for replacing a buffer
        /// in-flight frames still read (a ring growing at a frame boundary).
        template <typename Work>
        void withOtherFramesDrained(Work&& work)
        {
            for (int i = 1; i < kMaxInflightFrames; ++i) {
                dispatch_semaphore_wait(_semaphore, DISPATCH_TIME_FOREVER);
            }
            work();
            for (int i = 1; i < kMaxInflightFrames; ++i) {
                dispatch_semaphore_signal(_semaphore);
            }
        }

    private:
        dispatch_semaphore_t _semaphore;
    };
}

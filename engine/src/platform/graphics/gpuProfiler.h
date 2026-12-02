// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 17.09.2025
//

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace visutwin::canvas
{
    /**
     * GPU pass timing profiler: timestamps around every pass, resolved about two frames late.
     */
    class GpuProfiler
    {
    public:
        struct PassTiming
        {
            std::string name;
            double milliseconds = 0.0;
        };

        virtual ~GpuProfiler() = default;

        /** Disabled by default: sampling has a small cost. */
        void setEnabled(const bool value) { _enabled = value; }
        bool enabled() const { return _enabled; }

        /** Per-pass GPU times of the most recently resolved frame. */
        const std::vector<PassTiming>& passTimings() const { return _passTimings; }

        /** Sum of the pass times of the most recently resolved frame. */
        double frameMilliseconds() const { return _frameMilliseconds; }

        /**
         * The render version passTimings() describes (-1 before any), so a consumer counts each
         * frame once: timings arrive late and not every frame.
         */
        int renderVersion() const { return _renderVersion; }

    protected:
        /** One pass's raw samples, in submission order. */
        struct RawPass
        {
            std::string name;
            uint64_t start = 0;       // first sample (start of the pass's vertex work)
            uint64_t end = 0;         // last sample (end of its fragment work)
            bool valid = false;       // both samples were taken
        };

        /**
         * A pass costs the SMALLER of its own start-to-end interval and the delta from the
         * previous pass's end: overlapping passes inflate the former, a drawable wait the latter.
         * The first pass is measured from the previous frame's last end. A drawable wait inside a
         * pass's own interval cannot be separated.
         */
        void publishTimings(const std::vector<RawPass>& passes, double millisecondsPerTick, int renderVersion);

        bool _enabled = false;
        int _renderVersion = -1;
        std::vector<PassTiming> _passTimings;
        double _frameMilliseconds = 0.0;

        // The anchor of the next frame's first pass.
        uint64_t _previousFrameEnd = 0;
        bool _havePreviousFrameEnd = false;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.09.2026
//
// GpuProfiler::publishTimings: a pass's own interval counts the time it overlapped its neighbours,
// its end-to-end delta can swallow a drawable wait, so each pass costs the SMALLER of the two, and
// the frame's first pass is anchored to the previous frame's last end.
//
#include <cmath>
#include <cstdio>
#include <vector>

#include "platform/graphics/gpuProfiler.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    bool near(const double a, const double b)
    {
        return std::fabs(a - b) < 1e-9;
    }

    class Probe final : public GpuProfiler
    {
    public:
        using GpuProfiler::publishTimings;
        using GpuProfiler::RawPass;
    };

    Probe::RawPass pass(const char* name, const uint64_t start, const uint64_t end,
        const bool valid = true)
    {
        Probe::RawPass raw;
        raw.name = name;
        raw.start = start;
        raw.end = end;
        raw.valid = valid;
        return raw;
    }
}

int main()
{
    quietPasses();
    // A probe per case: the resolver carries an anchor from one frame to the next.
    Probe probe;

    // Three overlapping offscreen passes. Own intervals 10, 12, 12 (sum 34); end deltas 10, 5, 5
    // (sum 20), the span from the first start to the last end.
    probe.publishTimings({pass("a", 0, 10), pass("b", 3, 15), pass("c", 8, 20)}, 1.0, 0);
    check(probe.passTimings().size() == 3, "three passes published");
    check(near(probe.passTimings()[0].milliseconds, 10.0), "first pass keeps its own interval");
    check(near(probe.passTimings()[1].milliseconds, 5.0), "an overlapping pass costs its end delta");
    check(near(probe.passTimings()[2].milliseconds, 5.0), "and so does the next");
    check(near(probe.frameMilliseconds(), 20.0), "the frame is the sum of the deltas, not of the intervals");

    // After a 100-tick drawable wait: delta 103, own interval 3, and only the 3 is work.
    {
        Probe fresh;
        fresh.publishTimings({pass("scene", 0, 10), pass("compose", 110, 113)}, 1.0, 0);
        check(near(fresh.passTimings()[1].milliseconds, 3.0), "a pass that waited keeps its own interval");
        check(near(fresh.frameMilliseconds(), 13.0), "the drawable wait is not in the frame");
    }

    // Two drawable passes overlapping, 100..108 and 101..109: only the tick by which the second
    // outlasts the first is its own work.
    {
        Probe fresh;
        fresh.publishTimings({pass("scene", 0, 10), pass("compose", 100, 108), pass("overlay", 101, 109)}, 1.0, 0);
        check(near(fresh.passTimings()[1].milliseconds, 8.0), "the first drawable pass keeps its interval");
        check(near(fresh.passTimings()[2].milliseconds, 1.0), "the second costs only what it adds");
        check(near(fresh.frameMilliseconds(), 19.0), "two overlapping drawable passes are not counted twice");
    }

    // The first pass is measured against the previous frame's last end.
    {
        Probe fresh;
        fresh.publishTimings({pass("a", 0, 10)}, 1.0, 0);
        fresh.publishTimings({pass("prepass", 5, 12), pass("b", 11, 14)}, 1.0, 0);
        check(near(fresh.passTimings()[0].milliseconds, 2.0),
            "the first pass costs its delta from the previous frame's end");
        check(near(fresh.frameMilliseconds(), 4.0), "and the frame follows from it");
    }

    // An anchor from long ago only makes the delta larger; the minimum keeps the interval.
    {
        Probe fresh;
        fresh.publishTimings({pass("a", 0, 10)}, 1.0, 0);
        fresh.publishTimings({pass("prepass", 1000, 1004)}, 1.0, 0);
        check(near(fresh.frameMilliseconds(), 4.0), "an idle gap between frames is not charged to it");
    }

    // A pass with no samples reads 0 and does not move the reference end: "c"'s delta is 6 from
    // the last VALID end (16 had the invalid pass moved it).
    probe = Probe{};
    probe.publishTimings({pass("a", 0, 10), pass("lost", 0, 0, false), pass("c", 6, 16)}, 1.0, 0);
    check(near(probe.passTimings()[1].milliseconds, 0.0), "an invalid pass reads zero");
    check(near(probe.passTimings()[2].milliseconds, 6.0), "the delta after it runs from the last valid end");

    // A gap between two passes is idle, not work: the pass costs its own interval.
    probe = Probe{};
    probe.publishTimings({pass("a", 0, 10), pass("c", 12, 16)}, 1.0, 0);
    check(near(probe.passTimings()[1].milliseconds, 4.0), "a pass after an idle gap costs its interval");
    check(near(probe.frameMilliseconds(), 14.0), "the gap is not in the frame");

    // Ticks convert through the per-tick factor; an end before the previous end costs nothing.
    probe = Probe{};
    probe.publishTimings({pass("a", 0, 1000), pass("b", 500, 900)}, 0.001, 0);
    check(near(probe.passTimings()[0].milliseconds, 1.0), "ticks convert through the factor");
    check(near(probe.passTimings()[1].milliseconds, 0.0), "an end before the previous end costs nothing");

    // The timings name their frame: -1 before any, then the render version recorded, a few frames
    // late.
    probe = Probe{};
    check(probe.renderVersion() == -1, "no frame is described before any timings resolve");
    probe.publishTimings({pass("a", 0, 10)}, 1.0, 42);
    check(probe.renderVersion() == 42, "the timings name the frame they were recorded in");

    return finish("gpu-profiler-timing");
}

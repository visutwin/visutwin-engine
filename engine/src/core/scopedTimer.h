// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 25.09.2026
//
// Adds the fractional milliseconds a scope took to a running total (the frame statistics' phase
// timers).
//
#pragma once

#include <chrono>
#include <ctime>

namespace visutwin::canvas
{
    /**
     * CPU time of the CALLING THREAD in milliseconds, negative where the platform cannot say. It
     * stops while the thread waits, which tells work from waiting (see DisplayWaitScope).
     */
    inline double threadCpuMilliseconds()
    {
#if defined(CLOCK_THREAD_CPUTIME_ID)
        timespec now{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now) == 0) {
            return static_cast<double>(now.tv_sec) * 1000.0 + static_cast<double>(now.tv_nsec) * 1e-6;
        }
#endif
        return -1.0;
    }

    class ScopedMilliseconds
    {
    public:
        explicit ScopedMilliseconds(double& total)
            : _total(total), _start(std::chrono::steady_clock::now()) {}

        ~ScopedMilliseconds()
        {
            _total += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - _start).count();
        }

        ScopedMilliseconds(const ScopedMilliseconds&) = delete;
        ScopedMilliseconds& operator=(const ScopedMilliseconds&) = delete;

    private:
        double& _total;
        std::chrono::steady_clock::time_point _start;
    };
}

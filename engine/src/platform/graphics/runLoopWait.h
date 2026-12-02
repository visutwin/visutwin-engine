// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.10.2026
//
// A blocking wait that keeps the main run loop serviced. On macOS a pressed pointer is held until
// the main thread services its run loop; a frame wait blocking it instead turns every drag into a
// hang and a jump. Every display or GPU wait on the main thread goes through here.
//
#pragma once

#include <functional>

namespace visutwin::canvas
{
    /// Runs `wait` to completion; on the macOS main thread, on a serial queue while the main
    /// thread sits in its run loop. `wait` must not need the main thread.
    void waitServicingRunLoop(const std::function<void()>& wait);
}

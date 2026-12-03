// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
#pragma once

struct SDL_Window;

namespace visutwin::canvas
{
    /// The most the window's display can show above SDR white (1 for an SDR display), or 0 where
    /// the platform cannot say (then the surface's formats decide). macOS: its NSScreen's
    /// potential EDR value, the main screen's when the window has none yet.
    double displayHdrHeadroom(SDL_Window* window);
}

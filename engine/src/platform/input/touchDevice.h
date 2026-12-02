// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2025
//
#pragma once

#include <functional>
#include <utility>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_touch.h>

#include "core/eventHandler.h"
#include "inputConstants.h"

namespace visutwin::canvas
{
    /**
     * Touch-screen input: fires `touchstart`, `touchmove`, `touchend` and `touchcancel` with a
     * TouchEvent. Positions are window POINTS, converted from SDL's normalized coordinates by
     * setWindowSize, which a touch application must call (Engine does). A trackpad's fingers
     * are not touches.
     */
    class TouchDevice : public EventHandler
    {
    public:
        void handleEvent(const SDL_Event& event);

        /// Drop every tracked finger without an event (teardown).
        void detach();

        /// End every tracked finger with a `touchcancel` (on focus loss, where no end arrives).
        void cancelAll();

        /// The window size in points.
        void setWindowSize(int width, int height);

        /// Which devices' fingers are touches (default `isDirectTouchDevice`; null restores it).
        /// For tests, which cannot register an SDL touch device.
        void setDeviceFilter(std::function<bool(SDL_TouchID)> filter) { _deviceFilter = std::move(filter); }

        /// Fingers currently in contact, in the order they touched down.
        [[nodiscard]] const std::vector<Touch>& touches() const { return _touches; }

        [[nodiscard]] bool attached() const { return _attached; }

    private:
        std::vector<Touch>::iterator find(int64_t id);

        bool acceptsDevice(SDL_TouchID touchId) const;

        std::vector<Touch> _touches;
        std::function<bool(SDL_TouchID)> _deviceFilter;
        float _width = 1.0f;
        float _height = 1.0f;
        bool _attached = false;
    };
}

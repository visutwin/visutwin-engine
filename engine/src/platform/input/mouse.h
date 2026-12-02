// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2025
//
#pragma once

#include <array>

#include <SDL3/SDL_events.h>

#include "core/eventHandler.h"
#include "inputConstants.h"

namespace visutwin::canvas
{
    /**
     * Mouse state and edges, recorded as transitions as on Keyboard. Fires `mousedown`,
     * `mouseup`, `mousemove` and `mousewheel` with a MouseEvent carrying each move's own delta,
     * and `blur` after a focus loss released every held button (no `mouseup` fires for those).
     */
    class Mouse : public EventHandler
    {
    public:
        /// Feed one SDL event. Ignores everything that is not a mouse event.
        void handleEvent(const SDL_Event& event);

        /// Stop tracking and release every held button (see Keyboard::detach).
        void detach();

        /// Ends the frame: clears transitions and accumulated deltas. Only Engine calls it.
        void update();

        [[nodiscard]] bool isPressed(MouseButton button) const;
        [[nodiscard]] bool wasPressed(MouseButton button) const;
        [[nodiscard]] bool wasReleased(MouseButton button) const;

        /// Cursor position in window points, top-left origin.
        [[nodiscard]] float x() const { return _x; }
        [[nodiscard]] float y() const { return _y; }

        /// Movement summed over this frame so far, and wheel notches likewise.
        [[nodiscard]] float deltaX() const { return _deltaX; }
        [[nodiscard]] float deltaY() const { return _deltaY; }
        [[nodiscard]] float wheelDelta() const { return _wheelDelta; }

        /// Relative mouse mode (pointer lock): cursor hidden and locked, movement as deltas.
        void setRelativeMode(SDL_Window* window, bool enabled);
        [[nodiscard]] bool relativeMode() const { return _relativeMode; }

        [[nodiscard]] bool attached() const { return _attached; }

    private:
        static size_t index(MouseButton button);

        std::array<bool, 4> _buttons{};
        std::array<bool, 4> _pressedThisFrame{};
        std::array<bool, 4> _releasedThisFrame{};

        float _x = 0.0f;
        float _y = 0.0f;
        float _deltaX = 0.0f;
        float _deltaY = 0.0f;
        float _wheelDelta = 0.0f;
        bool _relativeMode = false;
        bool _attached = false;
    };
}

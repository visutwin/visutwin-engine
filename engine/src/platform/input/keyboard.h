// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2025
//
#pragma once

#include <unordered_map>

#include <SDL3/SDL_events.h>

#include "core/eventHandler.h"
#include "inputConstants.h"

namespace visutwin::canvas
{
    /**
     * Keyboard state (`isPressed`) and edges since the last `update` (`wasPressed`,
     * `wasReleased`). Fires `keydown` / `keyup` with a KeyboardEvent, and `blur` after a focus
     * loss released every held key (no `keyup` fires for those).
     *
     * DEVIATION: edges record transitions as they arrive instead of diffing key-map snapshots,
     * so a key pressed and released inside one frame reports both edges.
     * DEVIATION: events are fed in by the application (Engine::handleInputEvent) rather than
     * from DOM listeners.
     */
    class Keyboard : public EventHandler
    {
    public:
        /// Feed one SDL event; anything that is not a key event is ignored.
        void handleEvent(const SDL_Event& event);

        /// Stop tracking and release every held key (focus loss and teardown: a key held while
        /// focus moves away sends no key-up).
        void detach();

        /// Ends the frame by clearing the recorded transitions. Only Engine calls it.
        void update();

        [[nodiscard]] bool isPressed(Key key) const;
        [[nodiscard]] bool wasPressed(Key key) const;
        [[nodiscard]] bool wasReleased(Key key) const;

        /// True while any of shift/control/alt/meta is held, either side.
        [[nodiscard]] bool shift() const;
        [[nodiscard]] bool control() const;
        [[nodiscard]] bool alt() const;
        [[nodiscard]] bool meta() const;

        [[nodiscard]] bool attached() const { return _attached; }

    private:
        std::unordered_map<int, bool> _keys;
        /// Transitions since the last update(); a key tapped inside one frame is in both.
        std::unordered_map<int, bool> _pressedThisFrame;
        std::unordered_map<int, bool> _releasedThisFrame;
        bool _attached = false;
    };
}

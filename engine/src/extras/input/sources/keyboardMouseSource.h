// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
#pragma once

#include <array>

#include "extras/input/input.h"

namespace visutwin::canvas
{
    /**
     * Fills `key` (one lane per KeyCode, +1 the frame it went down, -1 up), `button` (left, middle,
     * right, likewise), `mouse` (movement in canvas points while a button is held) and `wheel`
     * (browser wheel pixels, positive toward the user).
     *
     * DEVIATION: listens to the engine's Mouse and Keyboard, not DOM pointer events; mouse events
     * synthesized from touches are ignored, the wheel's notches are scaled to 100 pixels each, and
     * there is no pointer lock.
     */
    class KeyboardMouseSource : public InputSource
    {
    public:
        enum KeyCode : int
        {
            A = 0, Z = 25,
            Digit0 = 26, Digit9 = 35,
            UP = 36, DOWN = 37, LEFT = 38, RIGHT = 39,
            SPACE = 40, SHIFT = 41, CTRL = 42,
            KEY_COUNT = 43
        };

        /// A..Z, 0..9 codes by letter or digit.
        static constexpr int letter(const char c) { return A + (c - 'A'); }

        KeyboardMouseSource();
        ~KeyboardMouseSource() override;

        void attach(Engine* engine) override;
        void detach() override;
        InputValues read() override;

        /// Ignores presses and the wheel (a HUD has the pointer); drags under way go on.
        void setPointerBlocked(const bool blocked) { _pointerBlocked = blocked; }

    private:
        void clearButtons();
        void setKey(int scancode, float value);

        std::array<float, KEY_COUNT> _keyPrev{};
        std::array<float, KEY_COUNT> _keyNow{};
        std::array<float, 3> _button{};
        bool _pointerDown = false;
        bool _pointerBlocked = false;
        std::vector<EventHandlePtr> _handles;
    };
}

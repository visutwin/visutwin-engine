// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2025
//
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "gamePads.h"
#include "inputConstants.h"

namespace visutwin::canvas
{
    class Keyboard;
    class Mouse;

    /**
     * Maps keyboard, mouse and pad inputs to named actions (any binding triggers it) and axes
     * (-1..1 from a positive and a negative binding). The devices are borrowed; a binding to an
     * absent device never fires.
     */
    class Controller
    {
    public:
        Controller(Keyboard* keyboard, Mouse* mouse, GamePads* gamepads)
            : _keyboard(keyboard), _mouse(mouse), _gamepads(gamepads) {}

        /// Bind keys to an action; calling again for the same action ADDS bindings.
        void registerKeys(const std::string& action, const std::vector<Key>& keys);
        void registerMouse(const std::string& action, MouseButton button);
        void registerPadButton(const std::string& action, PadButton button, size_t padIndex = 0);

        /// Bind an axis to a key pair (positive toward +1), a pad stick, or both.
        void registerKeyAxis(const std::string& axis, Key positive, Key negative);
        void registerPadAxis(const std::string& axis, PadAxis padAxis, size_t padIndex = 0);

        [[nodiscard]] bool isPressed(const std::string& action) const;
        [[nodiscard]] bool wasPressed(const std::string& action) const;
        [[nodiscard]] bool wasReleased(const std::string& action) const;

        /// -1..1. With keys and a stick bound, whichever is further from centre wins.
        [[nodiscard]] float axis(const std::string& name) const;

        /// Nothing to do: the edge queries read the devices' own state.
        void update() {}

    private:
        struct Binding
        {
            std::vector<Key> keys;
            std::vector<MouseButton> mouseButtons;
            std::vector<std::pair<size_t, PadButton>> padButtons;
        };

        struct AxisBinding
        {
            std::vector<std::pair<Key, Key>> keyPairs;      // positive, negative
            std::vector<std::pair<size_t, PadAxis>> padAxes;
        };

        template<typename KeyTest, typename MouseTest, typename PadTest>
        [[nodiscard]] bool testAction(const std::string& action, KeyTest keyTest,
            MouseTest mouseTest, PadTest padTest) const;

        Keyboard* _keyboard = nullptr;
        Mouse* _mouse = nullptr;
        GamePads* _gamepads = nullptr;

        std::unordered_map<std::string, Binding> _actions;
        std::unordered_map<std::string, AxisBinding> _axes;
    };
}

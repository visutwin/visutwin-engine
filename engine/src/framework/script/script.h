// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 28.12.2025
//
#pragma once

#include <concepts>
#include <cstdint>
#include <memory>

#include <core/eventHandler.h>

#include "framework/components/component.h"

#define SCRIPT_NAME(Name) \
    static constexpr const char* scriptName() { return Name; }

namespace visutwin::canvas
{
    class Entity;
    class ScriptComponent;

    /**
     * Base class of all scripts: optional lifecycle methods the engine calls.
     *
     * Fires on itself `enable` / `disable` and `state` (bool) when enabled() changes, and
     * `destroy` once as its component releases it; a `destroy` handler must not reach for
     * entity()->script(), which is already gone.
     *
     * @category Script
     */
    class Script: public EventHandler
    {
    public:
        /// Called before the script first runs.
        virtual void initialize() {}

        /// Called after every initialize() of the same tick or enabling chain.
        virtual void postInitialize() {}

        /// Called at the engine's fixed step.
        virtual void fixedUpdate(float /*fixedDt*/) {}

        virtual void update(float /*dt*/) {}

        /// Called after every script's update.
        virtual void postUpdate(float /*dt*/) {}

        /*
         * Called on a clone's script before it initializes, with the source's script of the same
         * name: copy the configuration the clone should share. The default copies nothing.
         */
        virtual void cloneFrom(const Script& /*source*/) {}

        /*
         * Called once the whole cloned subtree exists: remap references into the source
         * subtree with Component::remapCloned(pointer, map).
         */
        virtual void resolveClonedReferences(const Script& /*source*/, const CloneNodeMap& /*map*/) {}

        /// The script's own flag AND its component's active state.
        bool enabled() const;

        /// The script's own flag. A script not yet initialized initializes once its component
        /// is active.
        void setEnabled(bool value);

        /// The per-frame phases a script can take part in, one bit each.
        enum Phase : uint8_t
        {
            PHASE_UPDATE = 1,
            PHASE_POST_UPDATE = 2,
            PHASE_FIXED_UPDATE = 4,
            PHASE_ALL = PHASE_UPDATE | PHASE_POST_UPDATE | PHASE_FIXED_UPDATE
        };

        /// The phases T OVERRIDES, decided at compile time; a script is visited only in those.
        /// A member that cannot be named (overloaded, inaccessible) counts as overridden.
        template <typename T>
        static constexpr uint8_t phasesOf()
        {
            uint8_t phases = 0;
            if (!requires { requires std::same_as<decltype(&T::update), void (Script::*)(float)>; }) {
                phases |= PHASE_UPDATE;
            }
            if (!requires { requires std::same_as<decltype(&T::postUpdate), void (Script::*)(float)>; }) {
                phases |= PHASE_POST_UPDATE;
            }
            if (!requires { requires std::same_as<decltype(&T::fixedUpdate), void (Script::*)(float)>; }) {
                phases |= PHASE_FIXED_UPDATE;
            }
            return phases;
        }

        /// A new T that knows its phases; a script made any other way keeps PHASE_ALL.
        template <typename T>
        static std::unique_ptr<Script> make()
        {
            std::unique_ptr<Script> script = std::make_unique<T>();
            script->_phases = phasesOf<T>();
            return script;
        }

        uint8_t phases() const { return _phases; }

    protected:
        Entity* entity() const { return _entity; }

    private:
        friend class ScriptComponent;

        // Fires the state events when the effective state changed. `componentActive` is passed
        // in, not read: Entity::destroy disables a component while its entity reads as enabled.
        void syncState(bool componentActive);

        bool _enabled = true;
        bool _enabledOld = true;
        bool _initialized = false;
        bool _postInitialized = false;
        uint8_t _phases = PHASE_ALL;
        Entity* _entity = nullptr;
    };
}

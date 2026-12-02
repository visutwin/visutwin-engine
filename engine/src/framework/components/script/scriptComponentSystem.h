// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2025
//
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/sortedLoopArray.h"
#include "scriptComponent.h"
#include "framework/components/componentSystem.h"

namespace visutwin::canvas
{
    /*
     * Runs the scripts attached to entities.
     */
    class ScriptComponentSystem : public ComponentSystem<ScriptComponent, ScriptComponentData>
    {
    public:
        ScriptComponentSystem(Engine* engine)
            : ComponentSystem(engine, "script"),
              _components(executionOrderKey),
              _phaseComponents{SortedLoopArray<ScriptComponent*>(executionOrderKey),
                               SortedLoopArray<ScriptComponent*>(executionOrderKey),
                               SortedLoopArray<ScriptComponent*>(executionOrderKey)}
        {
        }

        std::unique_ptr<Component> addComponent(Entity* entity) override
        {
            auto component = std::make_unique<ScriptComponent>(this, entity);
            component->initializeComponentData();
            // Rising creation order, INSERTED sorted: setExecutionOrder may have moved a component past
            // the counter.
            component->_executionOrder = _executionCounter++;
            _components.insert(component.get());
            return component;
        }

        // From ~ScriptComponent. Not an overload of removeComponent(Entity*), which would hide the
        // virtual.
        void unregisterComponent(ScriptComponent* component)
        {
            _components.remove(component);
            for (int phase = 0; phase < kPhaseCount; ++phase) {
                if ((component->_phases & (1u << phase)) != 0) {
                    _phaseComponents[phase].remove(component);
                }
            }
        }

        /// Joins the phase lists in `gained` (Script::Phase bits); safe mid-loop.
        void componentGainedPhases(ScriptComponent* component, const uint8_t gained)
        {
            for (int phase = 0; phase < kPhaseCount; ++phase) {
                if ((gained & (1u << phase)) != 0) {
                    _phaseComponents[phase].insert(component);
                }
            }
        }

        /// Each list keeps its running loop index on the same component.
        void sortComponents()
        {
            _components.sort();
            for (auto& list : _phaseComponents) {
                list.sort();
            }
        }

        /// From Engine::start(): every script initializes before any post-initializes.
        void initialize()
        {
            // The loopIndex walk, so a script adding or removing a component does not break the sweep.
            for (_components.loopIndex = 0;
                 _components.loopIndex < static_cast<int>(_components.length);
                 _components.loopIndex++) {
                auto* component = _components.items[_components.loopIndex];
                if (component && component->active()) {
                    component->initializeScripts();
                }
            }
        }

        void postInitialize()
        {
            for (_components.loopIndex = 0;
                 _components.loopIndex < static_cast<int>(_components.length);
                 _components.loopIndex++) {
                auto* component = _components.items[_components.loopIndex];
                if (component && component->active()) {
                    component->postInitializeScripts();
                }
            }
        }

        void fixedUpdate(float fixedDt)
        {
            auto& list = _phaseComponents[kFixedUpdateList];
            for (list.loopIndex = 0; list.loopIndex < static_cast<int>(list.length); list.loopIndex++) {
                if (auto* component = list.items[list.loopIndex]) {
                    component->fixedUpdateScripts(fixedDt);
                }
            }
        }

        void update(float dt)
        {
            auto& list = _phaseComponents[kUpdateList];
            for (list.loopIndex = 0; list.loopIndex < static_cast<int>(list.length); list.loopIndex++) {
                if (auto* component = list.items[list.loopIndex]) {
                    component->updateScripts(dt);
                }
            }
        }

        void postUpdate(float dt)
        {
            auto& list = _phaseComponents[kPostUpdateList];
            for (list.loopIndex = 0; list.loopIndex < static_cast<int>(list.length); list.loopIndex++) {
                if (auto* component = list.items[list.loopIndex]) {
                    component->postUpdateScripts(dt);
                }
            }
        }

        /// For a Script::Phase bit.
        [[nodiscard]] size_t phaseComponentCount(const uint8_t phase) const
        {
            for (int index = 0; index < kPhaseCount; ++index) {
                if (phase == (1u << index)) {
                    return _phaseComponents[index].length;
                }
            }
            return 0;
        }

    private:
        static float executionOrderKey(ScriptComponent* const& component)
        {
            return component ? static_cast<float>(component->executionOrder()) : 0.0f;
        }

        // Indexed by the Script::Phase bit's position.
        static constexpr int kPhaseCount = 3;
        static constexpr int kUpdateList = 0;
        static constexpr int kPostUpdateList = 1;
        static constexpr int kFixedUpdateList = 2;
        static_assert(Script::PHASE_UPDATE == 1u << kUpdateList && Script::PHASE_POST_UPDATE == 1u << kPostUpdateList &&
            Script::PHASE_FIXED_UPDATE == 1u << kFixedUpdateList);

        SortedLoopArray<ScriptComponent*> _components;
        SortedLoopArray<ScriptComponent*> _phaseComponents[kPhaseCount];
        int _executionCounter = 0;
    };
}

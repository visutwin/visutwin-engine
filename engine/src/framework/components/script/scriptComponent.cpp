// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.01.2026
//
#include "scriptComponent.h"
#include <framework/entity.h>
#include "framework/script/scriptRegistry.h"
#include "scriptComponentSystem.h"

namespace visutwin::canvas
{
    ScriptComponent::~ScriptComponent()
    {
        // The entity is alive but this component is not, hence here and not later.
        for (const auto& entry : _scripts) {
            if (entry.instance) {
                entry.instance->fire("destroy");
            }
        }
        if (auto* scriptSystem = dynamic_cast<ScriptComponentSystem*>(system())) {
            scriptSystem->unregisterComponent(this);
        }
        // A script destroyed its entity from inside one of our loops: keep the scripts alive until
        // that loop unwinds; it frees the state (RunState).
        _run->alive = false;
        if (_run->depth > 0) {
            for (auto& entry : _scripts) {
                _run->retired.push_back(std::move(entry.instance));
            }
            (void)_run.release();
        }
    }

    template <typename Call>
    void ScriptComponent::forEachScript(Call&& call)
    {
        // By its own address: if `this` is destroyed below, the destructor leaves it to this loop.
        RunState* run = _run.get();
        ++run->depth;
        for (size_t i = 0;; ++i) {
            // `alive` first: once false, `this` and _scripts are gone.
            if (!run->alive || i >= _scripts.size()) {
                break;
            }
            if (Script* script = _scripts[i].instance.get()) {
                call(script);
            }
        }
        if (--run->depth == 0 && !run->alive) {
            delete run;
        }
    }

    template <typename Call>
    void ScriptComponent::runPhase(const uint8_t phase, Call&& call)
    {
        // Before reading the entity: most components have no script in most phases.
        if ((_phases & phase) == 0 || !active()) {
            return;
        }
        forEachScript([this, phase, &call](Script* script) {
            // Re-read per script: the one before may have disabled the entity.
            if ((script->_phases & phase) != 0 && script->_initialized && script->_enabled && active()) {
                call(script);
            }
        });
    }

    Script* ScriptComponent::create(const std::string& name, const ScriptCreateOptions& options)
    {
        // One instance per name.
        if (_scriptsIndex.contains(name)) {
            return nullptr;
        }

        auto* engine = _entity ? _entity->engine() : nullptr;
        if (!engine || !engine->scripts()) {
            return nullptr;
        }

        auto instance = engine->scripts()->create(name);
        if (!instance) {
            return nullptr;
        }

        Script* script = instance.get();

        script->_entity = _entity;
        script->_enabled = options.enabled;
        script->_enabledOld = options.enabled && active();

        if (const uint8_t gained = script->_phases & ~_phases) {
            _phases |= gained;
            if (auto* scripts = dynamic_cast<ScriptComponentSystem*>(system())) {
                scripts->componentGainedPhases(this, gained);
            }
        }
        _scripts.push_back({ name, std::move(instance) });
        _scriptsIndex[name] = _scripts.size() - 1;

        // Initialize now unless preloading.
        if (!options.preloading) {
            initializeScriptInstance(script);
        }

        return script;
    }

    void ScriptComponent::cloneFrom(const Component* source)
    {
        const auto* src = dynamic_cast<const ScriptComponent*>(source);
        if (!src) {
            return;
        }
        // By NAME, in order, with the enabled flag. None initializes here: that waits until the clone
        // is enabled, after Script::cloneFrom.
        _executionOrder = src->_executionOrder;
        for (const auto& entry : src->_scripts) {
            if (!entry.instance) {
                continue;
            }
            if (Script* script = create(entry.name, {.enabled = entry.instance->_enabled})) {
                script->cloneFrom(*entry.instance);
            }
        }
    }

    void ScriptComponent::resolveClonedReferences(const Component* source, const CloneNodeMap& map)
    {
        const auto* src = dynamic_cast<const ScriptComponent*>(source);
        if (!src) {
            return;
        }
        for (const auto& entry : src->_scripts) {
            const auto it = _scriptsIndex.find(entry.name);
            if (entry.instance && it != _scriptsIndex.end() && _scripts[it->second].instance) {
                _scripts[it->second].instance->resolveClonedReferences(*entry.instance, map);
            }
        }
    }

    void ScriptComponent::setExecutionOrder(const int value)
    {
        if (_executionOrder == value) {
            return;
        }
        _executionOrder = value;
        if (auto* scripts = dynamic_cast<ScriptComponentSystem*>(system())) {
            scripts->sortComponents();
        }
    }

    void ScriptComponent::onEnable()
    {
        // Initialize scripts created while inactive, `enable` first. Here and not in setEnabled, which
        // misses the entity becoming active.
        forEachScript([this](Script* script) {
            script->syncState(true);
            initializeScriptInstance(script);
        });
    }

    void ScriptComponent::onDisable()
    {
        forEachScript([](Script* script) { script->syncState(false); });
    }

    void ScriptComponent::initializeScriptInstance(Script* script)
    {
        if (!script) {
            return;
        }

        if (!active() || !script->enabled()) {
            return;
        }

        if (!script->_initialized) {
            script->_initialized = true;
            script->initialize();
        }

        if (!script->_postInitialized) {
            script->_postInitialized = true;
            script->postInitialize();
        }
    }

    void ScriptComponent::initializeScripts()
    {
        if (!active()) {
            return;
        }
        forEachScript([](Script* script) {
            if (!script->enabled() || script->_initialized) {
                return;
            }
            script->_initialized = true;
            script->initialize();
        });
    }

    void ScriptComponent::postInitializeScripts()
    {
        if (!active()) {
            return;
        }
        forEachScript([](Script* script) {
            if (!script->enabled() || !script->_initialized || script->_postInitialized) {
                return;
            }
            script->_postInitialized = true;
            script->postInitialize();
        });
    }

    void ScriptComponent::fixedUpdateScripts(const float fixedDt)
    {
        runPhase(Script::PHASE_FIXED_UPDATE, [fixedDt](Script* script) { script->fixedUpdate(fixedDt); });
    }

    void ScriptComponent::updateScripts(const float dt)
    {
        runPhase(Script::PHASE_UPDATE, [dt](Script* script) { script->update(dt); });
    }

    void ScriptComponent::postUpdateScripts(const float dt)
    {
        runPhase(Script::PHASE_POST_UPDATE, [dt](Script* script) { script->postUpdate(dt); });
    }
}

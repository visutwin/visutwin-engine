// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.09.2025
//
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <framework/script/script.h>
#include "framework/components/component.h"

namespace visutwin::canvas
{
    struct ScriptComponentData
    {
    };

    struct ScriptCreateOptions
    {
        bool enabled = true;
        bool preloading = false;
    };

    class ScriptComponent : public Component
    {
    public:
        ScriptComponent(IComponentSystem* system, Entity* entity) : Component(system, entity) {}
        ~ScriptComponent() override;

        Script* create(const std::string& name, const ScriptCreateOptions& options = {});

        template<typename T>
        T* create() {
            static_assert(std::is_base_of_v<Script, T>, "T must derive from Script");
            return static_cast<T*>(create(T::scriptName()));
        }

        [[nodiscard]] size_t scriptCount() const { return _scripts.size(); }

        Script* get(const std::string& name) const
        {
            const auto it = _scriptsIndex.find(name);
            return it != _scriptsIndex.end() ? _scripts[it->second].instance.get() : nullptr;
        }

        void initializeComponentData() override {};
        void cloneFrom(const Component* source) override;
        void resolveClonedReferences(const Component* source, const CloneNodeMap& map) override;

        /// Initializes scripts created while inactive (fires for the entity becoming active too).
        void onEnable() override;
        /// Fires `disable` / `state` on each script.
        void onDisable() override;
        /// initialize() on every script that has not had it. Kept apart from postInitialize, which
        /// must run after EVERY script in the application has initialized.
        void initializeScripts();

        void postInitializeScripts();

        void fixedUpdateScripts(float fixedDt);
        void updateScripts(float dt);
        void postUpdateScripts(float dt);

        int executionOrder() const { return _executionOrder; }
        /// Asks the system to re-sort its update order.
        void setExecutionOrder(int value);

    private:
        friend class ScriptComponentSystem;   // sets the creation-order default
        friend class Script;                  // setEnabled initializes through it

        void initializeScriptInstance(Script* script);

        // Safe against a script creating another (appended, so it runs this pass) or destroying its
        // own entity, and with it this component (RunState).
        template <typename Call>
        void forEachScript(Call&& call);

        struct ScriptEntry
        {
            std::string name;
            std::unique_ptr<Script> instance;
        };

        // Outlives the component while a loop runs over it: the destructor clears `alive`, hands
        // the scripts to `retired` and leaves the state for the outermost loop to free. Owned by hand,
        // not shared: a shared pointer per loop costs atomics for a case that almost never happens.
        struct RunState
        {
            int depth = 0;
            bool alive = true;
            std::vector<std::unique_ptr<Script>> retired;
        };

        // A component none of whose scripts implements the phase returns before touching its entity.
        template <typename Call>
        void runPhase(uint8_t phase, Call&& call);

        std::unordered_map<std::string, size_t> _scriptsIndex;

        std::vector<ScriptEntry> _scripts;
        std::unique_ptr<RunState> _run = std::make_unique<RunState>();
        // Script::Phase bits.
        uint8_t _phases = 0;
        int _executionOrder = 0;
    };
}

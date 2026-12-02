// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 06.09.2026
//
// ComponentSystemRegistry keeps an owning vector and two maps in step: `add` rejects a duplicate
// id or component type (keeping the first, still subscribed), and `remove` erases from all three.

#include <iostream>
#include <memory>
#include <string>

#include "framework/components/componentSystem.h"
#include "framework/components/componentSystemRegistry.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    /// Distinct component types so two systems can differ by type as well as id.
    class AlphaComponent : public Component
    {
    public:
        AlphaComponent(IComponentSystem* system, Entity* entity) : Component(system, entity) {}
        void initializeComponentData() override {}
    };

    class BetaComponent : public Component
    {
    public:
        BetaComponent(IComponentSystem* system, Entity* entity) : Component(system, entity) {}
        void initializeComponentData() override {}
    };

    struct EmptyData {};

    template <class C>
    class ProbeSystem : public ComponentSystem<C, EmptyData>
    {
    public:
        ProbeSystem(Engine* engine, const std::string& id, bool* aliveFlag)
            : ComponentSystem<C, EmptyData>(engine, id), _alive(aliveFlag)
        {
            if (_alive) { *_alive = true; }
        }
        ~ProbeSystem() override { if (_alive) { *_alive = false; } }

    private:
        bool* _alive;
    };
}

int main()
{
    std::cout << "component system registry\n";

    // A duplicate id is rejected, and the system already wired up survives.
    {
        // Declared before the registry: its destructor destroys the systems, which write them.
        bool firstAlive = false;
        bool secondAlive = false;
        ComponentSystemRegistry registry;

        auto first = std::make_unique<ProbeSystem<AlphaComponent>>(nullptr, "alpha", &firstAlive);
        auto* firstRaw = first.get();
        registry.add(std::move(first));
        check(registry.getById("alpha") == firstRaw, "the first system is registered");

        // Same id AND same component type — either check must reject it.
        auto second = std::make_unique<ProbeSystem<AlphaComponent>>(nullptr, "alpha", &secondAlive);
        registry.add(std::move(second));

        check(registry.getById("alpha") == firstRaw,
            "a duplicate id does not displace the system already registered");
        check(!secondAlive, "the rejected duplicate is destroyed rather than left owned");
        check(firstAlive, "the original system is still alive");
    }

    // A second system for the same component type under a DIFFERENT id is rejected too:
    // getByComponentType has one slot.
    {
        // Declared before the registry (see above).
        bool firstAlive = false;
        bool secondAlive = false;
        ComponentSystemRegistry registry;
        registry.add(std::make_unique<ProbeSystem<AlphaComponent>>(nullptr, "alpha", &firstAlive));
        registry.add(std::make_unique<ProbeSystem<AlphaComponent>>(nullptr, "other", &secondAlive));

        check(registry.getById("other") == nullptr,
            "a second system for the same component type is rejected");
        check(!secondAlive, "and is destroyed rather than left owned");
        check(registry.getByComponentType<AlphaComponent>() != nullptr,
            "the type lookup still resolves to the first");
    }

    // remove() clears all three containers together.
    {
        // Declared before the registry so they outlive it (see the blocks above).
        bool alphaAlive = false;
        bool betaAlive = false;
        bool replacementAlive = false;
        ComponentSystemRegistry registry;
        auto alpha = std::make_unique<ProbeSystem<AlphaComponent>>(nullptr, "alpha", &alphaAlive);
        auto* alphaRaw = alpha.get();
        registry.add(std::move(alpha));
        registry.add(std::make_unique<ProbeSystem<BetaComponent>>(nullptr, "beta", &betaAlive));

        check(registry.remove(alphaRaw), "remove reports success");
        check(!alphaAlive, "the removed system is destroyed");
        check(registry.getById("alpha") == nullptr, "the id lookup no longer resolves");
        check(registry.getByComponentType<AlphaComponent>() == nullptr,
            "the type lookup no longer resolves");
        check(registry.getById("beta") != nullptr && betaAlive,
            "an unrelated system is untouched");

        // Re-registering the id succeeds only if remove cleared every container.
        registry.add(std::make_unique<ProbeSystem<AlphaComponent>>(
            nullptr, "alpha", &replacementAlive));
        check(registry.getById("alpha") != nullptr && replacementAlive,
            "the id can be registered again after removal");
    }

    return finish("component system registry");
}

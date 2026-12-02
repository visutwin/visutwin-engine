// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.10.2026
//
// The live components of one engine, a creation-ordered list per component type.
//
#pragma once

#include <memory>
#include <vector>

#include "component.h"
#include "componentInstanceList.h"

namespace visutwin::canvas
{
    class MeshInstance;

    /**
     * @brief The components that belong to one engine, by type.
     * @ingroup group_framework_ecs
     *
     * Two engines in one process never see each other's components. A component joins at
     * construction, or when its entity is inserted under the engine's root, at its creation
     * position (AGENTS.md, component lists). One outliving its engine is let go by the destructor.
     * Main thread only.
     */
    class ComponentRegistry
    {
    public:
        ComponentRegistry() = default;
        ComponentRegistry(const ComponentRegistry&) = delete;
        ComponentRegistry& operator=(const ComponentRegistry&) = delete;

        ~ComponentRegistry()
        {
            for (auto& list : _lists) {
                if (list) {
                    list->release();
                }
            }
        }

        /// Creation order, no holes.
        template <class T>
        const std::vector<T*>& instances()
        {
            return list<T>().items();
        }

        /// For forEachLive and pendingHoles.
        template <class T>
        ComponentInstanceList<T>& list()
        {
            const ComponentTypeID id = componentTypeID<T>();
            if (id >= _lists.size()) {
                _lists.resize(id + 1);
            }
            if (!_lists[id]) {
                _lists[id] = std::make_unique<TypedList<T>>();
            }
            return static_cast<TypedList<T>*>(_lists[id].get())->items;
        }

        /// The batch mesh instances, which belong to no RenderComponent; the shadow caster collector
        /// reads them here. Maintained by BatchManager.
        std::vector<MeshInstance*>& batchMeshInstances() { return _batchMeshInstances; }

    private:
        struct ListBase
        {
            virtual ~ListBase() = default;
            /// The registry is going away.
            virtual void release() = 0;
        };

        template <class T>
        struct TypedList final : ListBase
        {
            ComponentInstanceList<T> items;

            void release() override
            {
                items.forEachLive([](T* component) {
                    static_cast<Component*>(component)->_registry = nullptr;
                });
            }
        };

        // Indexed by componentTypeID (small consecutive integers).
        std::vector<std::unique_ptr<ListBase>> _lists;
        std::vector<MeshInstance*> _batchMeshInstances;
    };

    template <class T>
    void Component::listInstance(T* /*self*/)
    {
        _instanceSerial = ++_lastInstanceSerial;
        _listAdd = [](ComponentRegistry& registry, Component* component) {
            registry.list<T>().add(static_cast<T*>(component));
        };
        _listRemove = [](ComponentRegistry& registry, Component* component) {
            registry.list<T>().remove(static_cast<T*>(component));
        };
        joinRegistry(resolveRegistry());
    }

    /// None when there is no registry (a renderer with no scene, a component in no engine).
    template <class T>
    const std::vector<T*>& instancesOf(ComponentRegistry* registry)
    {
        if (registry) {
            return registry->instances<T>();
        }
        static const std::vector<T*> none;
        return none;
    }
}

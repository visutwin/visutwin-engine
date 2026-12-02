// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.09.2025
//
#pragma once

#include <typeindex>
#include <unordered_map>

#include "core/eventHandler.h"

namespace visutwin::canvas
{
    class IComponentSystem;

    /*
     * Owns an application's component systems.
     */
    class ComponentSystemRegistry : public EventHandler
    {
    public:
        /// A duplicate id, or a second system for one component type, is REJECTED with an error and
        /// the first kept. Fires `add` on success.
        void add(std::unique_ptr<IComponentSystem> system);

        /// Fires `beforeremove` while the system is valid, then `remove`; false if not registered here.
        bool remove(IComponentSystem* system);

        IComponentSystem* getById(const std::string& id) const;

        template<typename ComponentType>
        IComponentSystem* getByComponentType() const
        {
            const auto it = _systemsByComponentType.find(std::type_index(typeid(ComponentType)));
            return it != _systemsByComponentType.end() ? it->second : nullptr;
        }

        /**
         * By runtime type_info, for when the concrete type is known only at runtime (clone).
         */
        IComponentSystem* getByComponentTypeInfo(const std::type_info& typeInfo) const
        {
            const auto it = _systemsByComponentType.find(std::type_index(typeInfo));
            return it != _systemsByComponentType.end() ? it->second : nullptr;
        }

    private:
        std::vector<std::unique_ptr<IComponentSystem>> _ownedSystems;
        std::unordered_map<std::string, IComponentSystem*> _systems;
        std::unordered_map<std::type_index, IComponentSystem*> _systemsByComponentType;
    };
}

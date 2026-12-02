// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2025
//

#pragma once

#include <string>
#include <typeinfo>

#include "component.h"
#include "framework/engine.h"
#include "framework/entity.h"

namespace visutwin::canvas
{
    class ComponentRegistry;
    /// Fires `add` when a component is created, then `beforeremove` (still valid) and `remove`.
    class IComponentSystem : public EventHandler
    {
    public:
        virtual ~IComponentSystem() = default;
        IComponentSystem(Engine* engine, const std::string& id) : _id(id), _engine(engine) {}

        virtual std::unique_ptr<Component> addComponent(Entity* entity) = 0;

        /// False when the entity has none.
        virtual bool removeComponent(Entity* entity) = 0;

        [[nodiscard]] const std::string& id() const { return _id; }
        Engine* engine() const { return _engine; }

        /// Null with no engine.
        ComponentRegistry* componentRegistry() const { return _engine ? &_engine->components() : nullptr; }

        virtual const std::type_info& componentType() const = 0;
    protected:
        std::string _id;
        Engine* _engine;
    };

    /*
    * Creates, removes and updates the components of one type.
    */
    template <class ComponentType, class DataType>
    class ComponentSystem : public IComponentSystem
    {
    public:
        ComponentSystem(Engine* engine, const std::string& id) : IComponentSystem(engine, id) {}

        std::unique_ptr<Component> addComponent(Entity* entity) override;

        bool removeComponent(Entity* entity) override;

        const std::type_info& componentType() const override { return typeid(ComponentType); }
    };
}

#include "componentSystem.inl"

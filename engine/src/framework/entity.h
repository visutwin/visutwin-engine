// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2025
//
#pragma once

#include <memory>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "components/componentSystemRegistry.h"
#include "components/script/scriptComponent.h"
#include "engine.h"
#include "entityId.h"
#include "components/component.h"
#include "scene/graphNode.h"

namespace visutwin::canvas
{
    class ScriptComponent;

    /**
     * @brief ECS entity — a GraphNode that hosts components defining its behavior.
     * @ingroup group_framework_ecs
     */
    class Entity : public GraphNode
    {
    public:
        Entity();
        virtual ~Entity();

        /// Unique in the process and never reused; a clone gets a new one.
        [[nodiscard]] EntityId id() const { return _id; }

        /// The live entity with this id in any engine, or null (also while it is being destroyed).
        [[nodiscard]] static Entity* findById(EntityId id);

        /// Names from below the root down to this entity joined by '/' ("Car/Wheel"); empty for the
        /// root. Engine::entityByPath resolves it to the FIRST child of each name.
        [[nodiscard]] std::string path() const;

        /// Tears down in a defined order (descendants, disable by `order()`, release in reverse creation
        /// order, `destroy` event). Idempotent; the destructor calls it. Does NOT free the node: the
        /// parent's `unique_ptr` (or the caller) owns it.
        void destroy();

        /// True once destroy() has begun, for component teardown that reaches back into the entity.
        [[nodiscard]] bool destroying() const { return _destroying; }

        /// By `Component::order()`, ties by creation order: lifecycle dispatch never walks the map.
        [[nodiscard]] std::vector<Component*> orderedComponents() const;

        Component* addComponentInstance(std::unique_ptr<Component> component, ComponentTypeID typeId)
        {
            if (!component) {
                return nullptr;
            }
            if (const auto it = _components.find(typeId); it != _components.end()) {
                return it->second;
            }

            auto* raw = component.get();
            _components[typeId] = raw;
            _componentStorage.push_back(std::move(component));

            if (typeId == componentTypeID<ScriptComponent>()) {
                _script = static_cast<ScriptComponent*>(raw);
            }

            return raw;
        }

        /// Disables, fires `beforeremove`, and destroys the component under `typeId`; false if absent.
        bool removeComponentInstance(ComponentTypeID typeId);

        [[nodiscard]] std::optional<ComponentTypeID> componentTypeIdOf(const Component* component) const;

        /// Removes the component through its owning system, so `beforeremove` / `remove` fire.
        template <class ComponentType>
        bool removeComponent()
        {
            return removeComponentOfType(componentTypeID<ComponentType>());
        }

        bool removeComponentOfType(ComponentTypeID typeId);

        template <class ComponentType>
        Component* addComponent()
        {
            const ComponentTypeID typeId = componentTypeID<ComponentType>();
            if (const auto it = _components.find(typeId); it != _components.end()) {
                return it->second;
            }

            if (!_engine || !_engine->systems()) {
                return nullptr;
            }

            auto* system = _engine->systems()->template getByComponentType<ComponentType>();
            if (!system) {
                return nullptr;
            }

            auto component = system->addComponent(this);
            if (!component) {
                return nullptr;
            }

            auto* raw = component.get();
            _components[typeId] = raw;
            _componentStorage.push_back(std::move(component));

            if constexpr (std::is_same_v<ComponentType, ScriptComponent>) {
                _script = static_cast<ScriptComponent*>(raw);
            }

            return raw;
        }

        /** Null when the entity has no component of that type. */
        template <class T>
        requires std::derived_from<T, Component>
        T* findComponent()
        {
            auto it = _components.find(componentTypeID<T>());
            if (it == _components.end()) {
                return nullptr;
            }
            return static_cast<T*>(it->second);
        }

        /** All components of this type in the entity and its descendants. */
        template <class T>
        requires std::derived_from<T, Component>
        std::vector<T*> findComponents()
        {
            std::vector<T*> result;

            const auto collect = [&result](auto&& self, GraphNode* node) -> void {
                if (auto* entity = dynamic_cast<Entity*>(node)) {
                    if (auto* component = entity->template findComponent<T>()) {
                        result.push_back(component);
                    }
                }

                for (const auto& child : node->children()) {
                    self(self, child.get());
                }
            };

            collect(collect, this);
            return result;
        }

        ScriptComponent* script() const { return _script; }

        Engine* engine() const { return _engine; }
        void setEngine(Engine* engine) { _engine = engine; }

        /** Propagates onEnable/onDisable to the components. */
        void onHierarchyStateChanged(bool enabled) override;

        /// Lists the subtree's components in the registry of the engine it is now under (a glTF
        /// container's are built in none), moving any from another engine's.
        void onInsertedIntoParent() override;

        /**
         * Deep copy of this entity and its Entity descendants, components through
         * Component::cloneFrom, then Component::resolveClonedReferences remaps references into the
         * copy. The clone has no parent and is the caller's to own until added to one.
         */
        Entity* clone() const;

        /// clone() leaves this child out: its owner rebuilds it, and a copy would draw the SOURCE's
        /// geometry.
        void setExcludedFromClone(const bool value) { _excludedFromClone = value; }
        [[nodiscard]] bool excludedFromClone() const { return _excludedFromClone; }

        const std::unordered_map<ComponentTypeID, Component*>& components() const { return _components; }

        /// The model file this entity's tree was instantiated from: set on the instance's root only.
        /// A saved scene loads the file again instead of writing the tree out.
        const std::string& sourceAsset() const { return _sourceAsset; }
        void setSourceAsset(std::string file) { _sourceAsset = std::move(file); }
        /// Part of a model's instance: a loaded scene finds it among the model's entities by name
        /// rather than creating it.
        [[nodiscard]] bool fromAsset() const { return _fromAsset; }
        void setFromAsset(const bool value) { _fromAsset = value; }

        /** Walks up the hierarchy: parser-built entities may not have _engine set themselves. */
        Engine* findEngine() const;

    private:
        Entity* cloneRecursively(CloneNodeMap& map) const;
        static void resolveClonedReferences(const Entity& source, Entity& clone, const CloneNodeMap& map);

        Engine* _engine = nullptr;
        EntityId _id;

        bool _destroying = false;
        bool _excludedFromClone = false;
        bool _fromAsset = false;
        std::string _sourceAsset;

        std::unordered_map<ComponentTypeID, Component*> _components;
        std::vector<std::unique_ptr<Component>> _componentStorage;

        ScriptComponent* _script = nullptr;
    };
}

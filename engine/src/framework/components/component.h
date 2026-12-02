// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2025
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <typeinfo>
#include <unordered_map>
#include <core/eventHandler.h>

namespace visutwin::canvas
{
    class IComponentSystem;
    class Entity;
    class GraphNode;

    /// Every node of a subtree Entity::clone copied, mapped to its copy.
    using CloneNodeMap = std::unordered_map<const GraphNode*, GraphNode*>;

    using ComponentTypeID = std::size_t;

    template <class T>
    class ComponentInstanceList;
    class ComponentRegistry;

    /// Small consecutive ids handed out by the engine library. Out of line so every image (engine,
    /// C library, extensions) sees one counter for a type.
    ComponentTypeID componentTypeIDByName(const char* typeName);

    template <typename T>
    ComponentTypeID componentTypeID() {
        static const ComponentTypeID id = componentTypeIDByName(typeid(T).name());
        return id;
    }

    /**
     * @brief Base class for ECS components that attach functionality to entities.
     * @ingroup group_framework_ecs
     */
    class Component : public EventHandler
    {
    public:
        explicit Component(IComponentSystem* system, Entity* entity);
        virtual ~Component() = default;

        Entity* entity() const;

        IComponentSystem* system() const { return _system; }

        virtual bool enabled() const { return _enabled; }
        virtual void setEnabled(bool value);

        /**
         * Enabled AND the entity enabled in the hierarchy: what onEnable / onDisable fire on. A loop
         * gathering components for a frame tests this, never enabled().
         */
        [[nodiscard]] bool active() const;

        virtual void initializeComponentData() = 0;

        // Lifecycle: active() became true.
        virtual void onEnable() {}

        virtual void onDisable() {}

        // After all hierarchy state changes have been processed.
        virtual void onPostStateChange() {}

        /// Enable/disable dispatch order, lowest first (disable in reverse); ties keep creation order.
        /// A rigid body is -1 so its body exists before siblings move or query it.
        [[nodiscard]] virtual int order() const { return 0; }

        /** Copies settings in Entity::clone; without an override the clone is default-constructed. */
        virtual void cloneFrom(const Component* /*source*/) {}

        /**
         * Second pass of Entity::clone, once the whole subtree exists: point references into the
         * cloned subtree at the copies (remapCloned). Override when holding a node or entity pointer.
         */
        virtual void resolveClonedReferences(const Component* /*source*/, const CloneNodeMap& /*map*/) {}

        /// The copy of `node` if it is inside the cloned subtree, else `node` itself.
        template <class T>
        static T* remapCloned(T* node, const CloneNodeMap& map)
        {
            if (!node) {
                return nullptr;
            }
            const auto it = map.find(node);
            return it != map.end() ? static_cast<T*>(it->second) : node;
        }

        /// Null while the entity is in no engine's hierarchy.
        [[nodiscard]] ComponentRegistry* registry() const { return _registry; }

        /// Moves this component into `registry` at its creation position.
        void joinRegistry(ComponentRegistry* registry);

    protected:
        /// Call from T's constructor (defined in componentRegistry.h, which that file includes).
        template <class T>
        void listInstance(T* self);

        /// Call from T's destructor.
        void unlistInstance();

        // Fires onEnable / onDisable only when the entity is enabled too.
        virtual void onSetEnabled(bool oldValue, bool newValue);

        Entity* _entity;
        bool _enabled = true;

    private:
        friend class ComponentRegistry;
        template <class T>
        friend class ComponentInstanceList;

        [[nodiscard]] ComponentRegistry* resolveRegistry() const;

        // Process-wide creation order, which instance lists are sorted by.
        inline static std::uint64_t _lastInstanceSerial = 0;
        std::uint64_t _instanceSerial = 0;

        ComponentRegistry* _registry = nullptr;
        void (*_listAdd)(ComponentRegistry&, Component*) = nullptr;
        void (*_listRemove)(ComponentRegistry&, Component*) = nullptr;

        IComponentSystem* _system;
    };
}

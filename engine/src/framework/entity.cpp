// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2025
//
#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

#include "entity.h"

#include "framework/components/componentRegistry.h"

#include "components/componentSystem.h"
#include "components/componentSystemRegistry.h"

namespace visutwin::canvas
{
    namespace
    {
        // Leaked on purpose: an entity held by a global may be freed after any static map.
        struct EntityIndex
        {
            std::mutex mutex;
            std::unordered_map<uint64_t, Entity*> entities;
        };

        EntityIndex& entityIndex()
        {
            static auto* index = new EntityIndex();
            return *index;
        }

        uint64_t nextEntityId()
        {
            static std::atomic<uint64_t> counter{0};
            return counter.fetch_add(1, std::memory_order_relaxed) + 1;
        }
    }

    Entity::Entity() : _id{nextEntityId()}
    {
        EntityIndex& index = entityIndex();
        const std::lock_guard lock(index.mutex);
        index.entities.emplace(_id.value, this);
    }

    Entity::~Entity()
    {
        // Idempotent; gives an entity not destroyed explicitly the defined teardown order.
        destroy();

        EntityIndex& index = entityIndex();
        const std::lock_guard lock(index.mutex);
        index.entities.erase(_id.value);
    }

    Entity* Entity::findById(const EntityId id)
    {
        if (!id) {
            return nullptr;
        }
        EntityIndex& index = entityIndex();
        const std::lock_guard lock(index.mutex);
        const auto it = index.entities.find(id.value);
        if (it == index.entities.end() || it->second->destroying()) {
            return nullptr;
        }
        return it->second;
    }

    std::string Entity::path() const
    {
        std::vector<const GraphNode*> chain;
        for (const GraphNode* node = this; node->parent(); node = node->parent()) {
            chain.push_back(node);
        }
        std::string result;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            if (!result.empty()) {
                result += '/';
            }
            result += (*it)->name();
        }
        return result;
    }

    std::vector<Component*> Entity::orderedComponents() const
    {
        // Creation order first (_componentStorage), never the hash map's order; the sort is stable.
        std::vector<Component*> ordered;
        ordered.reserve(_componentStorage.size());
        for (const auto& owned : _componentStorage) {
            if (owned) {
                ordered.push_back(owned.get());
            }
        }
        std::stable_sort(ordered.begin(), ordered.end(),
            [](const Component* a, const Component* b) {
                return a->order() < b->order();
            });
        return ordered;
    }

    void Entity::destroy()
    {
        if (_destroying) {
            return;
        }
        _destroying = true;

        // Descendants first, so a child reaching for a parent component while tearing down finds it.
        std::vector<Entity*> childEntities;
        childEntities.reserve(children().size());
        for (const auto& child : children()) {
            if (auto* childEntity = dynamic_cast<Entity*>(child.get())) {
                childEntities.push_back(childEntity);
            }
        }
        for (Entity* childEntity : childEntities) {
            const bool stillChild = std::any_of(children().begin(), children().end(),
                [childEntity](const auto& c) { return c.get() == childEntity; });
            if (stillChild) {
                childEntity->destroy();
            }
        }

        // Disable in order (the rigid body, order -1, first), then release the other way round.
        for (auto* component : orderedComponents()) {
            if (component && componentTypeIdOf(component) && component->enabled()) {
                component->onDisable();
            }
        }

        fire("destroy");

        // Release in reverse creation order, through the owning SYSTEM, so `beforeremove` and `remove`
        // fire as for an explicit removal. Re-check membership in case removing one sibling removed another.
        const auto ordered = orderedComponents();
        for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
            Component* component = *it;
            const auto typeId = component ? componentTypeIdOf(component) : std::nullopt;
            if (!typeId) {
                continue;
            }
            if (auto* system = component->system()) {
                system->removeComponent(this);
            } else {
                // No owning system: an entity assembled by hand.
                removeComponentInstance(*typeId);
            }
        }

        // Anything the loop could not place must not outlive its entity.
        _components.clear();
        while (!_componentStorage.empty()) {
            _componentStorage.pop_back();
        }
    }

    std::optional<ComponentTypeID> Entity::componentTypeIdOf(const Component* component) const
    {
        for (const auto& [typeId, candidate] : _components) {
            if (candidate == component) {
                return typeId;
            }
        }
        return std::nullopt;
    }

    bool Entity::removeComponentOfType(const ComponentTypeID typeId)
    {
        const auto it = _components.find(typeId);
        if (it == _components.end()) {
            return false;
        }
        if (Component* component = it->second; component && component->system()) {
            return component->system()->removeComponent(this);
        }
        return removeComponentInstance(typeId);
    }

    bool Entity::removeComponentInstance(const ComponentTypeID typeId)
    {
        const auto it = _components.find(typeId);
        if (it == _components.end()) {
            return false;
        }
        Component* component = it->second;

        // Disabled before unhooking, so it releases what onEnable acquired; not during destroy(), which
        // already disabled everything in order (a second onDisable).
        if (!_destroying && component && component->enabled()) {
            component->onDisable();
        }
        if (component) {
            component->fire("beforeremove");
        }

        // Re-lookup: onDisable or beforeremove callbacks may have mutated _components.
        if (const auto current = _components.find(typeId);
            current != _components.end() && current->second == component) {
            _components.erase(current);
        }
        if (typeId == componentTypeID<ScriptComponent>()) {
            _script = nullptr;
        }
        for (auto storage = _componentStorage.begin();
             storage != _componentStorage.end(); ++storage) {
            if (storage->get() == component) {
                _componentStorage.erase(storage);   // destroys it
                break;
            }
        }
        return true;
    }

    void Entity::onHierarchyStateChanged(const bool enabled)
    {
        GraphNode::onHierarchyStateChanged(enabled);

        // A component is active when its own flag and the hierarchy are both enabled. Dispatched in
        // Component::order(): a rigid body enables before siblings that use it; disable is the reverse.
        const auto ordered = orderedComponents();
        const auto dispatch = [enabled](Component* component) {
            if (!component || !component->enabled()) {
                return;
            }
            if (enabled) {
                component->onEnable();
            } else {
                component->onDisable();
            }
        };
        if (enabled) {
            for (auto* component : ordered) {
                dispatch(component);
            }
        } else {
            for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
                dispatch(*it);
            }
        }

        // Second pass: where a component wires itself to a sibling that had to exist first.
        for (auto* component : ordered) {
            if (component) {
                component->onPostStateChange();
            }
        }
    }

    void Entity::onInsertedIntoParent()
    {
        Engine* engine = findEngine();
        if (!engine) {
            return;
        }
        ComponentRegistry* registry = &engine->components();
        // No child-list compaction: this runs inside an insertion, maybe inside a loop over children.
        const auto join = [registry](const auto& self, GraphNode* node) -> void {
            if (auto* entity = dynamic_cast<Entity*>(node)) {
                for (const auto& [typeId, component] : entity->_components) {
                    component->joinRegistry(registry);
                }
            }
            node->forEachChild([&](GraphNode* child) { self(self, child); });
        };
        join(join, this);
    }

    Engine* Entity::findEngine() const
    {
        if (_engine) {
            return _engine;
        }
        auto* p = parent();
        while (p) {
            auto* entity = dynamic_cast<Entity*>(p);
            if (entity && entity->_engine) {
                return entity->_engine;
            }
            p = p->parent();
        }
        return nullptr;
    }

    Entity* Entity::clone() const
    {
        CloneNodeMap map;
        Entity* cloned = cloneRecursively(map);
        resolveClonedReferences(*this, *cloned, map);
        return cloned;
    }

    Entity* Entity::cloneRecursively(CloneNodeMap& map) const
    {
        auto* cloned = new Entity();
        map[this] = cloned;

        // Parser-built entities find the engine through an ancestor.
        auto* engine = findEngine();
        cloned->setEngine(engine);

        cloned->setName(name());
        cloned->tags().add(tags().list());
        cloned->setLocalPosition(localPosition());
        cloned->setLocalRotation(localRotation());
        cloned->setLocalScale(localScale());
        cloned->setEnabled(enabledLocal());
        cloned->_fromAsset = _fromAsset;
        cloned->_sourceAsset = _sourceAsset;
        // Not in a hierarchy yet: adding the clone to a parent fires onEnable.

        // Components in CREATION order, not the map's.
        for (const auto& srcComponent : _componentStorage) {
            const Component& srcRef = *srcComponent;
            auto* system = srcRef.system();

            // A component created outside its system (the GLB parser) finds the system by runtime type.
            if (!system && engine && engine->systems()) {
                system = engine->systems()->getByComponentTypeInfo(typeid(srcRef));
            }
            if (!system) {
                continue;
            }
            const auto typeId = componentTypeIdOf(srcComponent.get());
            if (!typeId) {
                continue;
            }

            // An earlier component may have created this one (a splat makes its render component): clone
            // into it rather than make a second.
            Component* raw = nullptr;
            if (const auto it = cloned->_components.find(*typeId); it != cloned->_components.end()) {
                raw = it->second;
            } else if (auto newComponent = system->addComponent(cloned)) {
                raw = cloned->addComponentInstance(std::move(newComponent), *typeId);
            }
            if (!raw) {
                continue;
            }
            raw->cloneFrom(srcComponent.get());
            raw->setEnabled(srcComponent->enabled());
        }

        // Entity children only, except one its owner rebuilds (setExcludedFromClone).
        for (const auto& child : children()) {
            if (const auto* childEntity = dynamic_cast<const Entity*>(child.get());
                childEntity && !childEntity->_excludedFromClone) {
                cloned->addChild(childEntity->cloneRecursively(map));
            }
        }

        return cloned;
    }

    void Entity::resolveClonedReferences(const Entity& source, Entity& clone, const CloneNodeMap& map)
    {
        for (const auto& srcComponent : source._componentStorage) {
            const auto typeId = source.componentTypeIdOf(srcComponent.get());
            if (!typeId) {
                continue;
            }
            if (const auto it = clone._components.find(*typeId); it != clone._components.end()) {
                it->second->resolveClonedReferences(srcComponent.get(), map);
            }
        }

        std::vector<const Entity*> sourceChildren;
        for (const auto& child : source.children()) {
            if (const auto* e = dynamic_cast<const Entity*>(child.get())) {
                sourceChildren.push_back(e);
            }
        }
        for (const auto* sourceChild : sourceChildren) {
            if (const auto it = map.find(sourceChild); it != map.end()) {
                resolveClonedReferences(*sourceChild, *static_cast<Entity*>(it->second), map);
            }
        }
    }
}

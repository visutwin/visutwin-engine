// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
#include "defaultAnimBinder.h"

#include <spdlog/spdlog.h>
#include <string>
#include <vector>

#include "framework/entity.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "scene/meshInstance.h"
#include "scene/morphInstance.h"

namespace visutwin::canvas
{
    DefaultAnimBinder::DefaultAnimBinder(Entity* entity) : _entity(entity)
    {
    }

    namespace
    {
        std::vector<std::string> splitPath(const std::string& path)
        {
            std::vector<std::string> parts;
            size_t start = 0;
            while (true) {
                const size_t slash = path.find('/', start);
                if (slash == std::string::npos) {
                    parts.push_back(path.substr(start));
                    return parts;
                }
                parts.push_back(path.substr(start, slash - start));
                start = slash + 1;
            }
        }

        // Follows parts[start..] down through direct children by name; null at a missing segment.
        GraphNode* walkPath(GraphNode* from, const std::vector<std::string>& parts, const size_t start)
        {
            GraphNode* current = from;
            for (size_t i = start; i < parts.size() && current; ++i) {
                GraphNode* next = nullptr;
                for (const auto& child : current->children()) {
                    if (child->name() == parts[i]) {
                        next = child.get();
                        break;
                    }
                }
                current = next;
            }
            return current;
        }
    }

    // A target is a '/' PATH from the model's root (the GLB parser's) or a bare name. A path is walked,
    // so same-named nodes in different branches stay apart, tried from the bound entity as the
    // path's parent, as its root, and deeper; the leaf name is searched only when no walk matches.
    GraphNode* DefaultAnimBinder::resolve(const std::string& path)
    {
        const auto it = _nodes.find(path);
        if (it != _nodes.end()) {
            return it->second;
        }

        if (!_entity) {
            return nullptr;
        }

        GraphNode* node = nullptr;
        const std::vector<std::string> parts = splitPath(path);
        if (parts.size() > 1) {
            node = walkPath(_entity, parts, 0);
            if (!node && _entity->name() == parts.front()) {
                node = walkPath(_entity, parts, 1);
            }
            if (!node) {
                if (GraphNode* anchor = _entity->findByName(parts.front())) {
                    node = walkPath(anchor, parts, 1);
                }
            }
            // Last resort, ambiguous under duplicate names: the leaf name alone.
            if (!node) {
                node = _entity->findByName(parts.back());
                if (node) {
                    spdlog::debug("DefaultAnimBinder: '{}' not found as a path under '{}', bound to the first '{}'",
                        path, _entity->name(), parts.back());
                }
            }
        } else {
            node = _entity->findByName(path);
        }
        _nodes[path] = node;
        return node;
    }

    void DefaultAnimBinder::unresolve(const std::string& path)
    {
        _nodes.erase(path);
        _morphInstances.erase(path);
        ++_version;
    }

    std::vector<MorphInstance*> DefaultAnimBinder::resolveMorphInstances(const std::string& path)
    {
        const auto it = _morphInstances.find(path);
        if (it != _morphInstances.end()) {
            return it->second;
        }

        std::vector<MorphInstance*> result;
        // glTF "weights" target the MESH node: the entity whose render component owns the morphs.
        if (auto* node = resolve(path)) {
            if (auto* entity = dynamic_cast<Entity*>(node)) {
                if (auto* render = entity->findComponent<RenderComponent>()) {
                    for (auto* meshInstance : render->meshInstances()) {
                        if (meshInstance && meshInstance->morphInstance()) {
                            result.push_back(meshInstance->morphInstance());
                        }
                    }
                }
            }
        }
        _morphInstances[path] = result;
        return result;
    }
}

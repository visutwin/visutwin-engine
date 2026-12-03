// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
#include "containerResource.h"

namespace visutwin::canvas
{
    namespace
    {
        void markFromAsset(GraphNode* node)
        {
            if (auto* entity = dynamic_cast<Entity*>(node)) {
                entity->setFromAsset(true);
            }
            for (const auto& child : node->children()) {
                if (child) {
                    markFromAsset(child.get());
                }
            }
        }
    }

    void ContainerResource::markInstance(Entity* root) const
    {
        if (!root) {
            return;
        }
        markFromAsset(root);
        root->setSourceAsset(_sourceFile);
    }
}

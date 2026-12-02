// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#include "annotation.h"

#include "framework/engine.h"
#include "framework/entity.h"

namespace visutwin::canvas
{
    void Annotation::postInitialize()
    {
        Engine* engine = entity() ? entity()->engine() : nullptr;
        if (!engine) {
            return;
        }

        engine->fire("annotation:add", this);

        // `destroy` fires while the entity and the engine are still alive.
        once("destroy", [this, engine]() {
            engine->fire("annotation:remove", this);
        });
    }
}

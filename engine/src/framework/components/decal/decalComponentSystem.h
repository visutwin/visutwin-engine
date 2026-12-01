// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
#pragma once

#include "decalComponent.h"
#include "framework/components/componentSystem.h"

namespace visutwin::canvas
{
    struct DecalComponentData
    {
    };

    class DecalComponentSystem : public ComponentSystem<DecalComponent, DecalComponentData>
    {
    public:
        explicit DecalComponentSystem(Engine* engine) : ComponentSystem(engine, "decal") {}
    };
}

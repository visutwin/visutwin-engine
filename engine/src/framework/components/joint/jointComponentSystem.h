// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2026
//
#pragma once

#include "framework/components/componentSystem.h"
#include "jointComponent.h"
#include "jointComponentData.h"

namespace visutwin::canvas
{
    class PhysicsWorld;

    /**
     * Builds the constraints once both ends have a body. Register it AFTER
     * RigidBodyComponentSystem, or the joints wait a frame.
     */
    class JointComponentSystem : public ComponentSystem<JointComponent, JointComponentData>
    {
    public:
        explicit JointComponentSystem(Engine* engine);
        ~JointComponentSystem() override;

    private:
        PhysicsWorld* _world = nullptr;
    };
}

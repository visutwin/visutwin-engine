// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2026
//
// Jolt-backed PhysicsWorld. Built only when VISUTWIN_PHYSICS_JOLT is on; the
// header is safe to include either way, but the factory returns null without it.
//
// An application opts in by handing the result to AppOptions::physicsWorld:
//
//     options.physicsWorld = createJoltPhysicsWorld();
//
// Nothing in the engine constructs one, the same rule component systems follow.
#pragma once

#include <memory>

#include "framework/physics/physicsWorld.h"

namespace visutwin::canvas
{
    /// Null, with an error logged, in a build without VISUTWIN_PHYSICS_JOLT.
    std::shared_ptr<PhysicsWorld> createJoltPhysicsWorld();
}

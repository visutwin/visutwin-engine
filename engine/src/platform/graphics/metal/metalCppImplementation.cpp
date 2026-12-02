// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 20.09.2026
//
// The metal-cpp *_PRIVATE_IMPLEMENTATION translation unit for a SHARED engine, which must
// resolve those symbols itself. A static build leaves it to the application, so this would
// collide there; an application with its own TU linking the dylib is fine (separate images).
#ifdef VISUTWIN_ENGINE_SHARED_BUILD

#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION

#include <QuartzCore/QuartzCore.hpp>

#endif

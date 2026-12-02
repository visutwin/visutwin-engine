// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Base of the backends' compute pipeline caches.
//
#pragma once

namespace visutwin::canvas
{
    /** Base of a backend's compute pipeline state objects. */
    class ComputePipelineBase
    {
    public:
        virtual ~ComputePipelineBase() = default;
    };
}

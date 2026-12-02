// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
#pragma once

#include <memory>

#include "core/math/matrix4.h"
#include "core/math/vector4.h"

namespace visutwin::canvas
{
    class RenderTarget;

    /**
     * One view of a multi-view camera (an XR eye or depth slice): drawn with its own matrices into
     * its own target, while the camera is culled, sorted and shadowed once for all views.
     */
    struct CameraView
    {
        /// GL-style clip space (z in [-1, 1]).
        Matrix4 projection = Matrix4::identity();

        /// World to view, and its inverse.
        Matrix4 view = Matrix4::identity();
        Matrix4 viewInverse = Matrix4::identity();

        /// Pixels of `renderTarget` (x, y, width, height), origin top-left.
        Vector4 viewport{0.0f, 0.0f, 1.0f, 1.0f};

        /// Holds the clear colour and the sky; a view without it (a nearer depth slice) clears to
        /// transparent black so it can be laid over the views behind it.
        bool background = true;

        /// Views never share a target: each pass clears its own.
        std::shared_ptr<RenderTarget> renderTarget;
    };
}

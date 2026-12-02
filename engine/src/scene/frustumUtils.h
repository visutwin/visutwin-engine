// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.02.2026
//
#pragma once

#include "core/math/primitives.h"
#include "core/shape/boundingBox.h"

namespace visutwin::canvas
{
    class Camera;
    class GraphNode;

    // Builds the camera's world-space frustum. Expensive: build once per camera or cascade and
    // test many bounds with isVisibleInFrustum().
    Frustum buildCameraFrustum(Camera* camera, GraphNode* cameraNode);

    // Conservative near plane boundaries.
    bool isVisibleInFrustum(const Frustum& frustum, const BoundingBox& bounds);

    // Builds the frustum for one AABB; avoid in loops.
    bool isVisibleInCameraFrustum(Camera* camera, GraphNode* cameraNode, const BoundingBox& bounds);
}

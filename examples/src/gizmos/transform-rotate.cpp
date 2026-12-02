// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Port of upstream gizmos/transform-rotate.
//
// A rotate gizmo on a default box.
//
// DEVIATIONS:
// - No controls panel: upstream's initial values apply.
// - Upstream's Grid script is the Grid extra used directly (Grid::attach).
// - The harness re-enables the camera controls every frame, so update() re-applies the gizmo's
//   pointer hold.
//
// The scene is shared by the three transform gizmo examples (transformGizmoExample.h).
//
#include "transformGizmoExample.h"
#include "framework/gizmo/rotateGizmo.h"

using namespace visutwin::canvas;

class TransformRotateExample final: public TransformGizmoExample<RotateGizmo>
{
public:
    TransformRotateExample(): TransformGizmoExample() {}
};

VISUTWIN_EXAMPLE_MAIN(TransformRotateExample)

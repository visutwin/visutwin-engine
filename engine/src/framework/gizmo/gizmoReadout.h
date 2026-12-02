// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 24.10.2026
//
// A text label a gizmo shows this frame, for the application to draw.
//
// DEVIATION: the gizmo keeps only what to show and where; the application draws it (the examples:
// examples/gizmoLabels.h).
//
#pragma once

#include <string>

namespace visutwin::canvas
{
    struct GizmoReadout
    {
        bool visible = false;
        /// The text, labels in their colour as text markup (`[color="#rrggbb"]X[/color]`).
        std::string markup;
        /// Canvas points from the top-left: the text's horizontal centre and top edge.
        float x = 0.0f;
        float y = 0.0f;
    };

    /// The gap between the point a label is placed below and its top edge, in canvas points.
    constexpr float kGizmoReadoutGap = 6.0f;
}

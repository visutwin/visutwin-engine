// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 24.10.2026
//
// The base of the transform and handle gizmos: snapping, drag maths and readout markup.
//
#pragma once

#include <string>

#include "core/math/color.h"
#include "framework/gizmo/gizmo.h"

namespace visutwin::canvas
{
    class DragGizmo : public Gizmo
    {
    public:
        DragGizmo(CameraComponent* camera, std::shared_ptr<Layer> layer, const std::string& name = "gizmo:drag");

        bool snap = false;
        /// For lengths and scale factors.
        float snapIncrement = 1.0f;
        /// In degrees.
        float snapAngleIncrement = 5.0f;

        /// `text` in `color`, as text markup (`[color="#rrggbb"]text[/color]`).
        static std::string labelMarkup(const std::string& text, const Color& color);

    protected:
        /// Each rounds to a multiple of the increment while snapping.
        float snapValue(float value, float increment) const;
        Vector3 snapVector(const Vector3& value, float increment) const;
        /// At least one increment, so a size never snaps to zero.
        float snapLength(float value) const;
        float snapAngle(float value) const;

        /// The normal of the plane through a line that best faces the camera. False when the line
        /// points at the camera.
        static bool lineNormal(const Vector3& dir, const Vector3& facing, Vector3& out);
    };
}

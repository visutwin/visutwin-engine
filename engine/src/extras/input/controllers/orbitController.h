// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
#pragma once

#include "extras/input/input.h"

namespace visutwin::canvas
{
    /**
     * Orbits a focus point: `rotate` turns the view within yawRange and pitchRange, `move` x and y
     * pan the focus, z scales the distance within zoomRange. Damping 0 = none, 1 = full.
     */
    class OrbitController : public InputController
    {
    public:
        // DEVIATION: 0.9 where upstream uses 0.98, so the camera follows the pointer instead of
        // trailing it. damp() reads these per millisecond.
        float rotateDamping = 0.9f;
        float moveDamping = 0.9f;
        float zoomDamping = 0.9f;

        /// The pan moves the focus across the horizontal plane (`move` x and y are right and
        /// forward, level with the ground) instead of the view plane.
        bool horizontalPan = false;

        void setPitchRange(const Vector2& range);
        [[nodiscard]] const Vector2& pitchRange() const { return _targetRootPose.pitchRange; }
        void setYawRange(const Vector2& range);
        [[nodiscard]] const Vector2& yawRange() const { return _targetRootPose.yawRange; }
        void setZoomRange(const Vector2& range);
        [[nodiscard]] const Vector2& zoomRange() const { return _targetChildPose.zRange; }

        void attach(const Pose& pose, bool smooth = true) override;
        void detach() override;
        const Pose& updatePose(InputFrame& frame, float dt) override;

    private:
        Pose _targetRootPose;
        Pose _rootPose;
        Pose _targetChildPose;
        Pose _childPose;
    };
}

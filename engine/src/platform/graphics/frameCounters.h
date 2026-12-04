// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 25.09.2026
//
// What one frame's rendering did, written by whoever does the work and read and reset by
// Engine::fillFrameStats. On the device, which every writer already holds.
//
#pragma once

namespace visutwin::canvas
{
    struct FrameCounters
    {
        int camerasRendered = 0;    ///< cameras the frame culled for
        int cullSetsReused = 0;     ///< (camera, layer) cull sets taken from an earlier frame unchanged
        int materialSwitches = 0;   ///< forward draws whose material differs from the previous draw's
        int forwardDrawCalls = 0;
        int shadowDrawCalls = 0;    ///< caster draws into a shadow map, every kind of light
        int motionDraws = 0;        ///< draws of moved or deformed instances into a motion-vector map
        int skinDrawCalls = 0;      ///< forward draws of skinned meshes
        int shadowMapUpdates = 0;   ///< shadow map faces rendered
        int lightClusters = 0;      ///< distinct cluster grids built
        int gsplats = 0;            ///< splats drawn (visible after culling)
        int multiDrawIndirectCalls = 0; ///< sub-draw lists issued as ONE indirect draw call (multiDraw)
        int deferredDraws = 0;      ///< draws left out while their pipeline or program builds

        /// Zeroed when the UPDATE begins, not the render: particles dispatch from the update.
        struct Compute
        {
            int dispatches = 0;     ///< dispatches encoded
            int passes = 0;         ///< computeDispatch calls, each one compute pass
        } compute;

        // Milliseconds, fractional.
        double cullTime = 0.0;
        double sortTime = 0.0;
        double forwardTime = 0.0;
        double shadowMapTime = 0.0;
        double skinTime = 0.0;
        double morphTime = 0.0;
        double lightClustersTime = 0.0;
    };
}

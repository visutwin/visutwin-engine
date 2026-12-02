// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "scene/morphInstance.h"

namespace visutwin::canvas
{
    class Camera;
    class ClipPlanes;
    class GraphicsDevice;
    class MeshInstance;
    class ProgramLibrary;

    /// What a motion-vector pass draws every mover of one camera with.
    struct MotionVectorView
    {
        /// The frame's jittered view-projection, the one the tested scene depth was drawn with.
        Matrix4 viewProjection = Matrix4::identity();
        /// Previous-frame world to that frame's clip space, both jitters out
        /// (motionPreviousClipFromWorld).
        Matrix4 previousClipFromWorld = Matrix4::identity();
        int frame = 0;
        /// As DepthOnlyShaders.
        const ClipPlanes* cameraClip = nullptr;
        const Vector3* lodViewer = nullptr;
        float lodJitter[2] = {0.0f, 0.0f};
    };

    /**
     * The matrix the motion program projects a PREVIOUS world position with: the stored
     * previous view-projection with the previous jitter added back and the current one taken
     * off (`jitters` as Camera::jitters()), so the motion is between the UNJITTERED images.
     */
    Matrix4 motionPreviousClipFromWorld(const Matrix4& previousViewProjection, const std::array<float, 4>& jitters);

    /**
     * Morph parameters of a motion draw: the strongest MAX_ACTIVE_TARGETS by the larger of the
     * two frames' weights, current weights in `params`, previous in `previousWeights`.
     */
    void motionMorphParams(const float* weights, const float* previousWeights, size_t weightCount,
        uint32_t vertexCount, MorphInstance::GpuMorphParams& params,
        std::array<float, MorphInstance::MAX_ACTIVE_TARGETS>& previousOut);

    /**
     * The motion palette as floats: entry 0 `previousClipFromLocal`, entry 1 the previous morph
     * weights, then `matrixCount` (current, previous) pairs.
     */
    void buildMotionPalette(std::vector<float>& out, const Matrix4& previousClipFromLocal,
        const std::array<float, MorphInstance::MAX_ACTIVE_TARGETS>& previousWeights,
        const float* palette, const float* previousPalette, size_t matrixCount);

    /**
     * Draws one mesh instance into a motion-vector map if it moved or deformed since the
     * previous frame; returns whether it drew. Pass EVERY instance, moved or not: the visit keeps
     * its history continuous. The caller owns the pass state and the instance selection.
     */
    bool drawMotionVectors(GraphicsDevice* device, ProgramLibrary* programLibrary, MeshInstance* meshInstance,
        const MotionVectorView& view, Camera* camera);
}

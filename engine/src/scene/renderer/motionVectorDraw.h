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
        /// The frame's view-projection, jitter included: the one the scene depth the pass
        /// tests against was drawn with.
        Matrix4 viewProjection = Matrix4::identity();
        /// A world position of the previous frame to that frame's clip space, with both
        /// frames' jitter taken out (motionPreviousClipFromWorld).
        Matrix4 previousClipFromWorld = Matrix4::identity();
        /// GraphicsDevice::renderVersion of the frame being drawn.
        int frame = 0;
        /// As DepthOnlyShaders: the camera's clipping planes, and where the visibility ranges
        /// are measured from with the crossfade's noise offset.
        const ClipPlanes* cameraClip = nullptr;
        const Vector3* lodViewer = nullptr;
        float lodJitter[2] = {0.0f, 0.0f};
    };

    /**
     * The matrix the motion program projects a PREVIOUS world position with.
     *
     * `previousViewProjection` is the camera's stored one (Camera::viewProjectionPrevious),
     * which carries the previous frame's jitter, and `jitters` Camera::jitters(): the current
     * frame's projection offset in [0], [1] and the previous frame's in [2], [3]. A jittered
     * projection draws a point at its unjittered NDC position minus the offset, so the result
     * adds the previous offset back (the history a temporal pass keeps holds the image without
     * it) and takes the current one off, which leaves the difference of the two projected
     * positions equal to the motion between the two UNJITTERED images.
     */
    Matrix4 motionPreviousClipFromWorld(const Matrix4& previousViewProjection, const std::array<float, 4>& jitters);

    /**
     * The morph parameters of a motion draw and the previous weights of the same targets.
     *
     * The targets active now and those active a frame ago need not be the same set, and the
     * vertex stage blends both frames from one list of target indices: the list is the
     * strongest MAX_ACTIVE_TARGETS by the larger of the two weights, with the current weights
     * in `params` and the previous ones in `previousWeights`.
     */
    void motionMorphParams(const float* weights, const float* previousWeights, size_t weightCount,
        uint32_t vertexCount, MorphInstance::GpuMorphParams& params,
        std::array<float, MorphInstance::MAX_ACTIVE_TARGETS>& previousOut);

    /**
     * The palette a motion draw binds, as floats: entry 0 `previousClipFromLocal`, entry 1 the
     * previous morph weights in its first eight floats, then `matrixCount` (current, previous)
     * pairs from `palette` and `previousPalette` (16 floats a matrix each).
     */
    void buildMotionPalette(std::vector<float>& out, const Matrix4& previousClipFromLocal,
        const std::array<float, MorphInstance::MAX_ACTIVE_TARGETS>& previousWeights,
        const float* palette, const float* previousPalette, size_t matrixCount);

    /**
     * Draws one mesh instance into a motion-vector map if it moved or deformed since the
     * previous frame, and answers whether it drew.
     *
     * Every instance a pass visits is given to this, moved or not: the visit is what keeps
     * its history (MeshInstance::motionHistory) continuous, so the frame it starts to move in
     * has a previous frame to compare with. The caller owns the pass state (blend, depth
     * test without write, depth bias, viewport) and which instances reach here.
     */
    bool drawMotionVectors(GraphicsDevice* device, ProgramLibrary* programLibrary, MeshInstance* meshInstance,
        const MotionVectorView& view, Camera* camera);
}

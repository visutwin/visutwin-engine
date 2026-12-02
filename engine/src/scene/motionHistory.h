// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
// Where a mesh instance was a frame ago: world transform and, if it deforms, palette and morph
// weights. Created on the first motion-vector pass visit; it counts as the previous frame only if
// updated in the frame right before, so after a gap the instance reads as not moved once.
#pragma once

#include <cstddef>
#include <vector>

#include "core/math/matrix4.h"

namespace visutwin::canvas
{
    class MotionHistory
    {
    public:
        struct State
        {
            /// The instance has a previous frame and is not where, or as, it was in it.
            bool moved = false;
            /// The previous frame's world transform (the current one without a history).
            Matrix4 previousWorld = Matrix4::identity();
            /// The previous palette and weights; null when update() was given none.
            const float* previousPalette = nullptr;
            const float* previousWeights = nullptr;
        };

        /// Records the instance's state in `frame` (renderVersion) and compares it with the frame
        /// before; later calls in the same frame (another camera) get the same answer.
        /// `palette` holds 16 floats a matrix; either array may be null with a count of 0.
        const State& update(int frame, const Matrix4& world, const float* palette, size_t paletteFloats,
            const float* weights, size_t weightCount);

        /// For an instance placed somewhere else rather than moved: the next update() reads as
        /// not moved.
        void reset() { _frame = kNoFrame; }

    private:
        static constexpr int kNoFrame = -2;

        int _frame = kNoFrame;
        Matrix4 _world = Matrix4::identity();
        std::vector<float> _palette;
        std::vector<float> _previousPalette;
        std::vector<float> _weights;
        std::vector<float> _previousWeights;
        State _state;
    };
}

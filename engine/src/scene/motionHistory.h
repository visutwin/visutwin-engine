// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
// Where a mesh instance was a frame ago: its world transform and, for one that deforms, its
// matrix palette and morph weights. A mesh instance gets one the first time a motion-vector
// pass visits it (MeshInstance::motionHistory), so nothing that never draws motion vectors
// pays for it.
//
// A history is only as good as its continuity: update() is called once for every frame the
// instance is visited, and what it kept counts as "the previous frame" only when it was kept
// in the frame right before. An instance visited again after a gap (it was culled, or the pass
// was off) reads as not moved for that one frame: there was no surface on screen to follow.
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
            /// The world transform of the previous frame (the current one without a history).
            Matrix4 previousWorld = Matrix4::identity();
            /// The previous frame's palette and weights, as long as the ones update() was
            /// given; null when it was given none.
            const float* previousPalette = nullptr;
            const float* previousWeights = nullptr;
        };

        /// Takes the instance's state in `frame` (GraphicsDevice::renderVersion) and answers
        /// how it compares with the frame before. The first call of a frame moves the history
        /// on; later calls of the same frame (another camera) get the same answer. `palette`
        /// is `paletteFloats` floats (16 a matrix) and `weights` `weightCount` floats; either
        /// may be null with a count of 0.
        const State& update(int frame, const Matrix4& world, const float* palette, size_t paletteFloats,
            const float* weights, size_t weightCount);

        /// Forgets the history: the next update() reads as not moved. For an instance placed
        /// somewhere else rather than moved there.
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

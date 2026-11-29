// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
#include "motionHistory.h"

#include <cstring>

namespace visutwin::canvas
{
    const MotionHistory::State& MotionHistory::update(const int frame, const Matrix4& world, const float* palette,
        const size_t paletteFloats, const float* weights, const size_t weightCount)
    {
        if (frame == _frame) {
            return _state;
        }
        // Kept in the frame right before, with the same shape: what is held is the previous frame.
        const bool continuous = _frame != kNoFrame && frame == _frame + 1 &&
            _palette.size() == paletteFloats && _weights.size() == weightCount;
        _frame = frame;

        if (continuous) {
            _state.previousWorld = _world;
            _previousPalette.swap(_palette);
            _previousWeights.swap(_weights);
        }
        _world = world;
        _palette.assign(palette, palette + (palette ? paletteFloats : 0));
        _weights.assign(weights, weights + (weights ? weightCount : 0));
        if (!continuous) {
            _state.previousWorld = _world;
            _previousPalette = _palette;
            _previousWeights = _weights;
        }

        static_assert(sizeof(Matrix4) == 64);
        const auto same = [](const std::vector<float>& a, const std::vector<float>& b) {
            return a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
        };
        // Bit for bit: an instance nothing touched returns the very matrix it returned before.
        _state.moved = continuous && (std::memcmp(&_state.previousWorld, &_world, sizeof(Matrix4)) != 0 ||
            !same(_palette, _previousPalette) || !same(_weights, _previousWeights));
        _state.previousPalette = _previousPalette.empty() ? nullptr : _previousPalette.data();
        _state.previousWeights = _previousWeights.empty() ? nullptr : _previousWeights.data();
        return _state;
    }
}

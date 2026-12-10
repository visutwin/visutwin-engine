// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.12.2026
//
// Scalar helpers shared by the engine; the float ones are the twins of the shader intrinsics.
//
#pragma once

#include <algorithm>
#include <bit>
#include <concepts>
#include <type_traits>

namespace visutwin::canvas
{
    /// `value` clamped to [0, 1].
    constexpr float saturate(const float value)
    {
        return std::clamp(value, 0.0f, 1.0f);
    }

    /// Hermite interpolation between the edges; a step at `edge0` when the edges are equal.
    constexpr float smoothstep(const float edge0, const float edge1, const float x)
    {
        if (edge0 == edge1) {
            return x < edge0 ? 0.0f : 1.0f;
        }
        const float t = saturate((x - edge0) / (edge1 - edge0));
        return t * t * (3.0f - 2.0f * t);
    }

    /// -1, 0 or 1.
    constexpr float sign(const float value)
    {
        return value > 0.0f ? 1.0f : (value < 0.0f ? -1.0f : 0.0f);
    }

    /// The smallest power of two not below `value`; 1 for anything below 2.
    constexpr int nextPowerOfTwo(const int value)
    {
        return value <= 1 ? 1 : static_cast<int>(std::bit_ceil(static_cast<unsigned>(value)));
    }

    /// `value` rounded up to a multiple of `alignment`, which must be a power of two (0 and 1
    /// leave the value as it is).
    template <std::unsigned_integral T>
    constexpr T alignUp(const T value, const std::type_identity_t<T> alignment)
    {
        if (alignment <= 1) {
            return value;
        }
        return (value + alignment - 1) & ~(alignment - 1);
    }
}

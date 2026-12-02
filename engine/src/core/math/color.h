// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <string>
#include <vector>
#include <array>

namespace visutwin::canvas
{
    /// A gamma-authored (sRGB) channel in linear space through the exact sRGB transfer function,
    /// the twin of the shaders' `srgbToLinear`. Negative input decodes to 0.
    inline float gammaToLinear(float c)
    {
        c = std::max(c, 0.0f);
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }

    /// The inverse of gammaToLinear (the shaders' `linearToSrgb`). Negative input encodes to 0.
    inline float linearToGamma(float c)
    {
        c = std::max(c, 0.0f);
        return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    }
    /**
     * @brief RGBA color with floating-point components in [0, 1].
     * @ingroup group_core_math
     */
    struct Color {
        float r;

        float g;

        float b;

        float a;

        explicit Color(const float r = 0.0f, const float g = 0.0f, const float b = 0.0f, const float a = 1.0f) : r(r), g(g), b(b), a(a) {}

        /// From the first 3 or 4 elements of `arr`.
        explicit Color(const std::vector<float>& arr);

        /// From `size` (3 or 4) floats.
        Color(const float* arr, size_t size);

        Color(const Color& other) = default;

        Color& operator=(const Color& other) = default;

        [[nodiscard]] Color clone() const;

        /// Returns self for chaining, as the other mutators do.
        Color& copy(const Color& rhs);

        [[nodiscard]] bool equals(const Color& rhs) const;

        /// Alpha defaults to 1.
        Color& set(float r, float g, float b, float a = 1.0f);

        /// Sets this to lhs + (rhs - lhs) * alpha; alpha outside [0, 1] extrapolates.
        Color& lerp(const Color& lhs, const Color& rhs, float alpha);

        /// Gamma to linear, of `src` or in place when it is null.
        Color& linear(const Color* src = nullptr);

        /// Linear to gamma, of `src` or in place when it is null.
        Color& gamma(const Color* src = nullptr);

        /// Multiplies rgb; alpha is unchanged.
        Color& mulScalar(float scalar);

        /// Parses '#RRGGBBAA' or '#RRGGBB'.
        Color& fromString(const std::string& hex);

        Color& fromArray(const std::vector<float>& arr, size_t offset = 0);

        Color& fromArray(const float* arr, size_t size, size_t offset = 0);

        /// '#RRGGBB', or '#RRGGBBAA' with alpha; with asArray or any channel above 1, "r, g, b, a".
        [[nodiscard]] std::string toString(bool alpha = false, bool asArray = false) const;

        /// Writes the components into `arr` at `offset` (a new array when it is empty).
        [[nodiscard]] std::vector<float> toArray(std::vector<float> arr = {}, size_t offset = 0, bool alpha = true) const;

        void toArray(float* arr, size_t size, size_t offset = 0, bool alpha = true) const;

        bool operator==(const Color& other) const;
        bool operator!=(const Color& other) const;

        static const Color BLACK;
        static const Color BLUE;
        static const Color CYAN;
        static const Color GRAY;
        static const Color GREEN;
        static const Color MAGENTA;
        static const Color RED;
        static const Color WHITE;
        static const Color YELLOW;

    private:
        static std::array<uint8_t, 3> intToBytes24(uint32_t i);

        static std::array<uint8_t, 4> intToBytes32(uint32_t i);

        static float clamp(float value, float min, float max);
    };
}
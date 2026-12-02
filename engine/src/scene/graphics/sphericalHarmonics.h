// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <array>
#include <cstdint>

#include "core/math/vector3.h"

namespace visutwin::canvas
{
    /**
     * @brief Order-2 spherical harmonics projection of environment radiance for ambient light probes.
     * @ingroup group_scene_renderer
     *
     * The 9 premultiplied irradiance coefficients of Scene::setAmbientSH, evaluated as
     * `sh[0] + sh[1]*x + sh[2]*y + sh[3]*z + sh[4]*xz + sh[5]*zy + sh[6]*yx + sh[7]*(3z^2-1) + sh[8]*(x^2-y^2)`.
     * A uniform environment of radiance A gives a flat ambient of A, as Scene::setAmbientLight.
     */
    namespace sh
    {
        /// Projects a float RGB(A) equirect (the skybox's direction convention) onto premultiplied SH9.
        /// @param pixels row-major, top row = v0; @param channels 3 or 4 floats per pixel.
        std::array<Vector3, 9> projectEquirect(const float* pixels, int width, int height, int channels = 4);

        /// 8-bit sRGB: decoded to linear first.
        std::array<Vector3, 9> projectEquirect(const uint8_t* pixels, int width, int height, int channels = 4);

        /// Evaluates SH9 irradiance in a normalized direction: the CPU mirror of the shader.
        Vector3 evaluate(const std::array<Vector3, 9>& coefficients, const Vector3& direction);
    }
}

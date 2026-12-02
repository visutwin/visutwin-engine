// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.07.2026
//
#pragma once

#include <memory>

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Texture;

    /**
     * @brief LTC lookup tables for physically-based area lights.
     * @ingroup group_scene_renderer
     *
     * The two 64x64 RGBA16F LUTs of the LTC rect-light evaluation: inverse LTC matrix, and the
     * Fresnel / geometry magnitude terms.
     * DEVIATION: upstream loads the tables as an app-supplied JSON asset; embedded here so area
     * lights need no configuration.
     */
    namespace AreaLightLuts
    {
        struct Textures
        {
            std::shared_ptr<Texture> lut1;
            std::shared_ptr<Texture> lut2;
        };

        /// Both LUT textures, uploaded, linear-filtered, clamp-to-edge.
        Textures create(GraphicsDevice* device);
    }
}

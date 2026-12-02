// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//

#pragma once

#include <cstdint>
#include <vector>

namespace visutwin::canvas
{
    /// Scene-level clustered lighting settings.
    struct LightingParams
    {
        bool shadowsEnabled = true;

        bool cookiesEnabled = false;
        /// Under clustered lighting, a shaped light shades as an LTC area light only while this
        /// is set; outside clustered lighting shapes always apply.
        bool areaLightsEnabled = false;
        /// The area light shapes clustered lighting supports; a disabled shape shades as
        /// punctual and its code is compiled out of the cluster loop.
        bool areaLightRectEnabled = true;
        bool areaLightDiskEnabled = true;
        bool areaLightSphereEnabled = true;

        /// The clustered area light shapes as a mask, 1 << LightShape; 0 when they are off.
        uint32_t areaLightShapes() const
        {
            if (!areaLightsEnabled) {
                return 0u;
            }
            return (areaLightRectEnabled ? 1u << 1 : 0u) | (areaLightDiskEnabled ? 1u << 2 : 0u) |
                (areaLightSphereEnabled ? 1u << 3 : 0u);
        }

        /// The cluster grid; index memory is cellsX * cellsY * cellsZ * maxLightsPerCell bytes.
        int cellsX = 12;
        int cellsY = 16;
        int cellsZ = 12;
        int maxLightsPerCell = 48;

        /// Resolution of the clustered local shadow atlas; followed live (resized in place).
        int shadowAtlasResolution = 2048;
        /// How the atlas is split into slots. Empty: one equal square per shadow-casting light;
        /// otherwise `atlasSplit[0]` squares on a side, `atlasSplit[1 + i * n + j]` splitting
        /// cell (i, j) again.
        std::vector<int> atlasSplit;
        /// Sizes each light's slot by its coverage of the view instead of equal squares (ignored
        /// while `atlasSplit` is given). DEVIATION: no upstream counterpart.
        bool atlasImportanceSizing = false;
        /// Resolution of the clustered cookie atlas, created once a clustered light has a cookie
        /// and `cookiesEnabled` is set.
        int cookieAtlasResolution = 2048;
    };
}

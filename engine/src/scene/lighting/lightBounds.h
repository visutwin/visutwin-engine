// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.09.2026
//
// World-space bounds of what a local light can reach, for the cluster grid.
//
// Free functions so a test can hold them: too small drops lighting, too large wastes cells,
// and neither shows in a render.
#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>

#include "core/math/vector3.h"
#include "core/shape/boundingBox.h"

namespace visutwin::canvas
{
    /**
     * The exact axis-aligned bound of a spot light's lit volume: the spherical
     * SECTOR of radius `range` and half-angle `outerConeAngleDegrees` about
     * `direction`, with its apex at `position`.
     *
     * Taken from the sector's support function, so it is tight in every orientation.
     * DEVIATION: upstream bounds a transformed box, far looser for a narrow cone; the grid is
     * sized from these bounds, so slack coarsens every cell.
     */
    inline BoundingBox spotConeAabb(const Vector3& position, const Vector3& direction,
        const float range, const float outerConeAngleDegrees)
    {
        Vector3 axis = direction;
        if (axis.lengthSquared() < 1e-12f) {
            axis = Vector3(0.0f, -1.0f, 0.0f);
        } else {
            axis = axis.normalized();
        }

        const float outer = std::clamp(outerConeAngleDegrees, 0.0f, 180.0f)
            * (std::numbers::pi_v<float> / 180.0f);

        // The sector's reach along an axis at cosine cosPhi from the light's axis; never below
        // zero, since the apex is always inside.
        const auto reach = [&](const float cosPhi) {
            const float phi = std::acos(std::clamp(cosPhi, -1.0f, 1.0f));
            const float extent = (phi <= outer) ? range : range * std::cos(phi - outer);
            return std::max(extent, 0.0f);
        };

        // Along +e_i the cosine is axis[i], along -e_i it is -axis[i].
        const Vector3 reachPositive(reach(axis[0]), reach(axis[1]), reach(axis[2]));
        const Vector3 reachNegative(reach(-axis[0]), reach(-axis[1]), reach(-axis[2]));
        const Vector3 low = position - reachNegative;
        const Vector3 high = position + reachPositive;
        return BoundingBox((low + high) * 0.5f, (high - low) * 0.5f);
    }

    /** An omni light reaches its range in every direction. */
    inline BoundingBox omniAabb(const Vector3& position, const float range)
    {
        return BoundingBox(position, Vector3(range, range, range));
    }
}

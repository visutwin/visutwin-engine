// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.10.2026
//
// What a light shades with: its linear colour and scalar intensity, for every light loop (main
// array, clusters, volumetric fog), so none treats a dimmed light differently.
//
#pragma once

#include <cmath>

#include "core/math/color.h"

namespace visutwin::canvas
{
    struct LightRadiance
    {
        float linearColor[3] = {0.0f, 0.0f, 0.0f};
        float intensity = 0.0f;
    };

    /// The light's linear colour, as `linearColor * intensity`.
    ///
    /// Reproduced quirk: at intensity 1 or more the colour is decoded then scaled; BELOW 1 the
    /// decoded colour is scaled by intensity^2.2 and goes up with intensity 1 (0.5 shades at
    /// about 0.22). A non-positive intensity goes up as black at 0. The lightmapper's split
    /// copies rely on the 2.2 power.
    inline LightRadiance lightRadiance(const Color& color, const float intensity)
    {
        LightRadiance out;
        if (intensity >= 1.0f) {
            out.linearColor[0] = gammaToLinear(color.r);
            out.linearColor[1] = gammaToLinear(color.g);
            out.linearColor[2] = gammaToLinear(color.b);
            out.intensity = intensity;
        } else if (intensity > 0.0f) {
            const float scale = std::pow(intensity, 2.2f);
            out.linearColor[0] = gammaToLinear(color.r) * scale;
            out.linearColor[1] = gammaToLinear(color.g) * scale;
            out.linearColor[2] = gammaToLinear(color.b) * scale;
            out.intensity = 1.0f;
        }
        return out;
    }

    /// The intensity at 1 or more, its 2.2 power below.
    inline float linearScaleForIntensity(const float intensity)
    {
        if (intensity >= 1.0f) {
            return intensity;
        }
        return intensity > 0.0f ? std::pow(intensity, 2.2f) : 0.0f;
    }

    /// Inverse of linearScaleForIntensity.
    inline float intensityForLinearScale(const float linearScale)
    {
        if (linearScale >= 1.0f) {
            return linearScale;
        }
        return linearScale > 0.0f ? std::pow(linearScale, 1.0f / 2.2f) : 0.0f;
    }

    /// The intensity of each of `count` baked copies of a light. Reproduced quirk:
    /// pow(I^2.2 / count, 1 / 2.2), so a light of intensity 1 or more bakes brighter than it lights.
    inline float bakeCopyIntensity(const float intensity, const int count)
    {
        const float copies = static_cast<float>(count > 1 ? count : 1);
        return std::pow(std::pow(intensity > 0.0f ? intensity : 0.0f, 2.2f) / copies, 1.0f / 2.2f);
    }
}

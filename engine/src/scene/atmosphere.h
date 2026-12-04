// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// The scene's atmosphere: the block both models read (Scene::setAtmosphereUniforms) and what the
// Hillaire model adds to it. ARCHITECTURE.md, atmosphere.
//
#pragma once

#include "core/math/color.h"
#include "core/math/vector3.h"

namespace visutwin::canvas
{
    enum class AtmosphereModel : int
    {
        /// Single scattering marched per sky pixel.
        Nishita = 0,
        /// Hillaire's tables: multiple scattering, ozone, and aerial perspective on geometry.
        Hillaire = 1,
    };

    /// The atmosphere block, the lighting block's six atmosphere vec4s: Earth seen from the ground
    /// by default. Lengths in metres, directions in world axes.
    struct AtmosphereUniforms
    {
        /// The planet's centre relative to the camera; the camera's altitude is its distance less
        /// the radius.
        float planetCenter[3] = {0.0f, -6371000.0f, 0.0f};
        float planetRadius = 6371000.0f;
        float atmosphereRadius = 6471000.0f;
        float sunIntensity = 22.0f;
        /// The cosine of the sun disc's angular radius.
        float sunDiskCos = 0.9998f;
        float reserved0 = 0.0f;
        float rayleighScattering[3] = {5.5e-6f, 13.0e-6f, 22.4e-6f};
        float rayleighScaleHeight = 8500.0f;
        float mieScattering = 21.0e-6f;
        float mieScaleHeight = 1200.0f;
        float mieAnisotropy = 0.758f;
        float reserved1 = 0.0f;
        /// Toward the sun.
        float sunDirection[3] = {0.0f, 1.0f, 0.0f};
        float reserved2 = 0.0f;
        float cameraAltitude = 0.0f;
        float primarySteps = 32.0f;
        float secondarySteps = 8.0f;
        float reserved3 = 0.0f;
    };
    static_assert(sizeof(AtmosphereUniforms) == 96);

    /// What the Hillaire model adds to the atmosphere block.
    struct HillaireAtmosphereSettings
    {
        /// Fogged materials take the air between the camera and them.
        bool aerialPerspective = true;
        /// The metres in a world unit, for aerial perspective.
        float metresPerUnit = 1.0f;
        /// How far the aerial-perspective volume reaches, in metres; farther surfaces take its last
        /// slice.
        float aerialDepth = 32000.0f;
        /// Per metre at the ground; the Mie extinction is the scattering plus this. A tenth of the
        /// default scattering, as the Nishita model's extinction is 1.1 times it.
        float mieAbsorption = 2.1e-6f;
        /// Per metre at the ozone layer's peak.
        Vector3 ozoneAbsorption{0.650e-6f, 1.881e-6f, 0.085e-6f};
        float ozoneAltitude = 25000.0f;
        /// The ozone density falls linearly to zero this far above and below its peak.
        float ozoneHalfWidth = 15000.0f;
        /// Linear; the ground the sky lights and that lights the sky.
        Color groundAlbedo{0.3f, 0.3f, 0.3f, 1.0f};
        /// Scales the second and higher orders of scattering (1 physical, 0 single scattering only).
        float multipleScattering = 1.0f;
    };
}

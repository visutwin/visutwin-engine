// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream materials/anisotropy-disc.
//
// Khronos' AnisotropyDiscTest: brushed-metal discs whose anisotropy direction comes from a
// direction map (circular, radial, spiral), so the highlight sweeps around each disc.
//
#include "gltfShowcase.h"

using namespace visutwin::canvas;

class AnisotropyDiscExample final : public GltfShowcaseExample
{
public:
    AnisotropyDiscExample()
        : GltfShowcaseExample({.model = "models/AnisotropyDiscTest.glb",
          .envAtlas = "cubemaps/morning-env-atlas.png",
          .skyboxIntensity = 1.5f,
          .skyboxYaw = 70.0f,
          .modelEuler = Vector3(30.0f, 90.0f, 0.0f),
          .modelPosition = Vector3(0.0f, 0.0f, 1.0f),
          .modelScale = Vector3(0.8f, 0.8f, 0.8f),
          .cameraYaw = 90.0f,
          .cameraDistance = 6.0f,
          .lightColor = Color(1.0f, 1.0f, 0.0f, 1.0f)})
    {
    }
};

VISUTWIN_EXAMPLE_MAIN(AnisotropyDiscExample)

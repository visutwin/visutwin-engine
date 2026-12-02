// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream materials/dispersion.
//
// Khronos' DispersionTest: glass prisms refracting the scene colour grab with rising
// KHR_materials_dispersion strength.
//
#include "gltfShowcase.h"

using namespace visutwin::canvas;

class DispersionExample final : public GltfShowcaseExample
{
public:
    DispersionExample()
        : GltfShowcaseExample({.model = "models/dispersion-test.glb",
          .skyboxMip = 1,
          .cameraPosition = Vector3(0.0f, 0.3f, 1.0f),
          .distanceMax = 0.15f,
          .nearClip = 0.01f,
          .farClip = 2.0f,
          .clearColor = Color(0.2f, 0.2f, 0.2f, 1.0f),
          .sceneColorMap = true})
    {
    }
};

VISUTWIN_EXAMPLE_MAIN(DispersionExample)

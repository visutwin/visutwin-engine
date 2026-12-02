// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream materials/transmission-roughness.
//
// Khronos' TransmissionRoughnessTest: transmissive spheres and slabs blurring the scene more as
// their roughness rises.
//
#include "gltfShowcase.h"

using namespace visutwin::canvas;

class TransmissionRoughnessExample final : public GltfShowcaseExample
{
public:
    TransmissionRoughnessExample()
        : GltfShowcaseExample({.model = "models/TransmissionRoughnessTest.glb",
          .envAtlas = "cubemaps/table-mountain-env-atlas.png",
          .skyboxIntensity = 1.5f,
          .skyboxYaw = 70.0f,
          .modelEuler = Vector3(0.0f, 90.0f, 0.0f),
          .cameraYaw = 90.0f,
          .cameraDistance = 2.0f,
          .clearColor = Color(0.1f, 0.1f, 0.1f, 1.0f),
          .sceneColorMap = true,
          .lightColor = Color(1.0f, 1.0f, 1.0f, 1.0f)})
    {
    }
};

VISUTWIN_EXAMPLE_MAIN(TransmissionRoughnessExample)

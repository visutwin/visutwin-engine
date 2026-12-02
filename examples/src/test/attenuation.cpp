// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream test/attenuation.
//
// Khronos' AttenuationTest: transmissive slabs (KHR_materials_transmission / _volume) whose
// attenuation colour, distance and thickness vary. No light or environment (upstream loads the
// atlas but never assigns it), only a grey ambient.
//
#include "gltfShowcase.h"

using namespace visutwin::canvas;

class AttenuationExample final : public GltfShowcaseExample
{
public:
    AttenuationExample()
        : GltfShowcaseExample({.model = "models/AttenuationTest.glb",
          .envAtlas = "cubemaps/morning-env-atlas.png",
          .modelEuler = Vector3(0.0f, 90.0f, 0.0f),
          .modelPosition = Vector3(0.0f, 0.0f, 1.0f),
          .modelScale = Vector3(0.8f, 0.8f, 0.8f),
          .cameraYaw = 90.0f,
          .cameraDistance = 24.0f,
          .toneMapping = TONEMAP_LINEAR,
          .sceneColorMap = true})
    {
    }

protected:
    bool create() override
    {
        if (!GltfShowcaseExample::create()) {
            return false;
        }
        // The atlas is loaded but not used: no environment lighting and no sky.
        scene()->setEnvAtlas(nullptr);
        scene()->setAmbientLight(0.9f, 0.9f, 0.9f);
        return true;
    }
};

VISUTWIN_EXAMPLE_MAIN(AttenuationExample)

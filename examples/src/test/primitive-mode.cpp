// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream test/primitive-mode.
//
// Khronos' PrimitiveModeNormalsTest: one shape as points, line strips and triangles, without
// normals (left) and with them (right). Triangles without normals are flat-shaded, as glTF requires.
//
// DEVIATION: a glTF point primitive takes the engine's point path, which has no normal and is
// unlit, 3 pixels across on Metal (1 on Vulkan): points WITH normals come out unlit too, and on
// Metal fill each sphere solid where upstream's one-pixel points leave it speckled.
//
#include "gltfShowcase.h"

using namespace visutwin::canvas;

class PrimitiveModeExample final : public GltfShowcaseExample
{
public:
    PrimitiveModeExample()
        : GltfShowcaseExample({.model = "models/PrimitiveModeNormalsTest.glb",
          .envAtlas = "cubemaps/morning-env-atlas.png",
          .skyboxIntensity = 1.0f,
          .modelEuler = Vector3(0.0f, 90.0f, 0.0f),
          .lightColor = Color(1.0f, 1.0f, 0.0f, 1.0f)})
    {
    }

protected:
    bool create() override
    {
        if (!GltfShowcaseExample::create()) {
            return false;
        }
        // The start pose is given outright rather than framed from the model's bounds.
        Entity* camera = _cameraComponent->entity();
        auto* controls = camera->script()
            ? static_cast<CameraControls*>(camera->script()->get(CameraControls::scriptName()))
            : nullptr;
        if (controls) {
            camera->setPosition(27.0f, 0.0f, 3.0f);
            controls->setFocusPoint(Vector3(2.0f, 0.0f, 3.0f));
            controls->storeResetState();
        }
        return true;
    }
};

VISUTWIN_EXAMPLE_MAIN(PrimitiveModeExample)

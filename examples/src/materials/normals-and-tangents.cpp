// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream materials/normals-and-tangents.
//
// Khronos' NormalTangentTest: spheres whose normal map, read through the mesh's own tangents,
// should light every sphere alike, front and back faces too.
//
#include "gltfShowcase.h"

using namespace visutwin::canvas;

class NormalsAndTangentsExample final : public GltfShowcaseExample
{
public:
    NormalsAndTangentsExample()
        : GltfShowcaseExample({.model = "models/NormalTangentTest.glb",
          .skyboxIntensity = 1.5f,
          .skyboxYaw = 70.0f,
          .modelEuler = Vector3(0.0f, 90.0f, 0.0f),
          .modelPosition = Vector3(0.0f, 0.0f, 1.0f),
          .modelScale = Vector3(0.8f, 0.8f, 0.8f),
          .cameraPitch = 0.0f,
          .cameraYaw = 90.0f,
          .cameraDistance = 3.0f})
    {
    }

protected:
    bool create() override
    {
        if (!GltfShowcaseExample::create()) {
            return false;
        }

        // A white directional light casting shadows
        Entity* light = createDirectionalLight(Vector3(45.0f, 180.0f, 0.0f), Color(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, true);
        if (auto* lightComponent = light->findComponent<LightComponent>()) {
            lightComponent->setShadowBias(0.2f);
            lightComponent->setShadowNormalBias(0.05f);
            lightComponent->setShadowResolution(2048);
        }
        return true;
    }
};

VISUTWIN_EXAMPLE_MAIN(NormalsAndTangentsExample)

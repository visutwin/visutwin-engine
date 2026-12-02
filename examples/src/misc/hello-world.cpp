// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream misc/hello-world.
//
// A rotating unit box with a default material, a directional light and a camera.
//
#include <memory>

#include "exampleApp.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

class HelloWorldExample final : public ExampleApp
{
public:
    HelloWorldExample() : ExampleApp({}) {}

protected:
    bool create() override
    {
        _material = std::make_shared<StandardMaterial>();
        _box = createPrimitive("box", _material.get());
        _box->setName("cube");

        auto* camera = createCamera(Vector3(0.0f, 0.0f, 3.0f));
        camera->setName("camera");
        if (auto* cameraComponent = camera->findComponent<CameraComponent>()) {
            cameraComponent->camera()->setClearColor(Color(0.5f, 0.6f, 0.9f, 1.0f));
        }

        auto* light = createDirectionalLight(Vector3(45.0f, 0.0f, 0.0f));
        light->setName("light");
        return true;
    }

    void update(const float dt) override
    {
        _box->rotate(10.0f * dt, 20.0f * dt, 30.0f * dt);
    }

private:
    std::shared_ptr<StandardMaterial> _material;
    Entity* _box = nullptr;
};

VISUTWIN_EXAMPLE_MAIN(HelloWorldExample)

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.12.2026
//
// Material::depthShader: a multisampled camera's depth prepass draws a custom-shader material with it,
// and its scene pass with the override. Every draw's shader and material, on a stub device.

#include <algorithm>
#include <iostream>
#include <memory>
#include <vector>

#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "platform/graphics/shader.h"
#include "scene/materials/shaderMaterial.h"
#include "support/check.h"
#include "support/stubDevice.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    struct Drawn
    {
        const Shader* shader;
        const Material* material;
    };

    class RecordingDevice final : public StubGraphicsDevice
    {
    public:
        using StubGraphicsDevice::StubGraphicsDevice;
        void draw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indices, const int instances, const int slot,
            const bool first, const bool last) override
        {
            draws.push_back({_shader.get(), _material});
            StubGraphicsDevice::draw(primitive, indices, instances, slot, first, last);
        }
        std::vector<Drawn> draws;
    };
}

int main()
{
    std::cout << std::unitbuf;
    auto device = std::make_shared<RecordingDevice>(StubGraphicsDevice::Options{
        .size = {64, 64}, .cpuBuffers = true, .recordDraws = true, .renderTargets = true});
    auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem>(device);

    Entity* cameraEntity = addTo(engine->root(), newEntity(engine.get(), "Camera"));
    cameraEntity->setLocalPosition(0.0f, 0.0f, 10.0f);
    auto* camera = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());
    camera->rendering().useCameraFrame = true;
    camera->rendering().samples = 4;
    camera->requestSceneDepthMap(true);

    const auto colour = std::make_shared<Shader>(device.get(), ShaderDefinition{.name = "colour"});
    const auto depth = std::make_shared<Shader>(device.get(), ShaderDefinition{.name = "depth"});
    auto material = std::make_shared<ShaderMaterial>("custom", colour);
    Entity* box = addTo(engine->root(), newEntity(engine.get(), "Box"));
    auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
    render->setMaterial(material.get());
    render->setType("box");
    engine->start();

    const auto frame = [&] {
        device->draws.clear();
        engine->update(1.0f / 60.0f);
        engine->render();
    };
    const auto count = [&](const std::shared_ptr<Shader>& shader) {
        return std::count_if(device->draws.begin(), device->draws.end(), [&](const Drawn& d) { return d.shader == shader.get(); });
    };

    std::cout << "a custom shader, 4 samples, the scene depth requested\n";
    frame();
    check(count(colour) == 1 && count(depth) == 0, "without a depth shader: the scene pass alone draws its own shader");
    material->setDepthShader(depth);
    frame();
    const auto first = std::find_if(device->draws.begin(), device->draws.end(), [&](const Drawn& d) { return d.shader == depth.get(); });
    check(count(depth) == 1 && first->material == material.get(), "with one: the prepass draws it, its material bound");
    check(count(colour) == 1, "and the scene pass the colour shader");

    std::cout << "\nsingle-sampled: the scene pass writes the depth itself\n";
    camera->rendering().samples = 1;
    frame();
    check(count(depth) == 0 && count(colour) == 1, "no prepass, so no depth shader");

    return finish("depth shader");
}

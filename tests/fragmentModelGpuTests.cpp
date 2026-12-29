// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// drawModel() in a fragment chunk, through the engine on this build's real device: a box whose
// forward-fragment-user override writes the model matrix's translation as its colour reads back
// as the entity's position. Metal binds the model block to the vertex stage alone unless the
// fragment stage gets it too; Vulkan's push constants reach both. The shading normal of a two-sided
// box, its transform mirrored or not, is read back the same way. Label `gpu`.
// This executable carries the metal-cpp implementation unit.
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"
#include "support/check.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    constexpr int kSize = 64;

    // The written colour is the model's translation; the lit colour and fog are left alone.
    constexpr const char* kChunk = R"slang(
float3 forwardUserLitColor(float3 color, float3 albedo, float3 worldNormal, float3 worldPos)
{
    return color;
}

float forwardUserFogFactor(float fogFactor, float3 worldPos)
{
    return fogFactor;
}

float3 forwardUserFragmentEnd(float3 color, float3 worldPos, float3 worldNormal)
{
    return drawModel()[3].xyz;
}
)slang";

    // The normal shaded with, from [-1, 1] to a colour.
    constexpr const char* kNormalChunk = R"slang(
float3 forwardUserLitColor(float3 color, float3 albedo, float3 worldNormal, float3 worldPos)
{
    return color;
}

float forwardUserFogFactor(float fogFactor, float3 worldPos)
{
    return fogFactor;
}

float3 forwardUserFragmentEnd(float3 color, float3 worldPos, float3 worldNormal)
{
    return worldNormal * 0.5 + 0.5;
}
)slang";
}

int main()
{
    const Backend backend = defaultBackend();
    if (backend == Backend::Metal) {
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "metal");
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << '\n';
        return 1;
    }
    const SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | (backend == Backend::Vulkan ? SDL_WINDOW_VULKAN : SDL_WINDOW_METAL);
    SDL_Window* window = SDL_CreateWindow("fragment-model", 64, 64, flags);
    SDL_Renderer* renderer = backend == Backend::Metal ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!window || (backend == Backend::Metal && !renderer)) {
        std::cerr << "window or renderer failed: " << SDL_GetError() << '\n';
        return 1;
    }
    {
        GraphicsDeviceOptions deviceOptions;
        deviceOptions.backend = backend;
        deviceOptions.window = window;
        if (renderer) {
            deviceOptions.swapChain = SDL_GetRenderMetalLayer(renderer);
        }
        std::shared_ptr<GraphicsDevice> device = createGraphicsDevice(deviceOptions);
        if (!check(device != nullptr, std::string("a ") + backendName(backend) + " device is created")) {
            return finish("fragment model");
        }
        auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem>(device);

        TextureOptions colourOptions;
        colourOptions.name = "fragment-model-colour";
        colourOptions.width = kSize;
        colourOptions.height = kSize;
        colourOptions.format = PixelFormat::PIXELFORMAT_RGBA8;
        colourOptions.mipmaps = false;
        auto colour = std::make_shared<Texture>(device.get(), colourOptions);
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = colour.get();
        targetOptions.name = "fragment-model-target";
        const auto target = device->createRenderTarget(targetOptions);

        // A box at (0.25, 0.5, 0.75), seen head-on from 4 units away.
        auto* cameraEntity = addTo(engine->root(), newEntity(engine.get(), "camera"));
        cameraEntity->setLocalPosition(0.25f, 0.5f, 4.75f);
        auto* cameraComponent = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());
        cameraComponent->camera()->setRenderTarget(target);

        auto material = std::make_shared<StandardMaterial>();
        material->setShaderChunk("forward-fragment-user", kChunk);
        const auto mesh = createMeshFromGeometry(device, createBoxGeometry());
        auto* box = addTo(engine->root(), newEntity(engine.get(), "box"));
        box->setLocalPosition(0.25f, 0.5f, 0.75f);
        auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
        render->addMeshInstance(std::make_unique<MeshInstance>(mesh.get(), material.get(), box));

        engine->setDeferUnreadyDraws(false);
        engine->start();
        for (int i = 0; i < 3; ++i) {
            engine->update(1.0f / 60.0f);
            engine->render();
        }
        std::vector<uint8_t> pixels;
        const bool read = colour->read(pixels) && pixels.size() >= static_cast<size_t>(kSize * kSize * 4);
        if (check(read, "the frame reads back")) {
            const uint8_t* centre = pixels.data() + (static_cast<size_t>(kSize / 2) * kSize + kSize / 2) * 4;
            std::cout << "  centre (" << int(centre[0]) << ' ' << int(centre[1]) << ' ' << int(centre[2]) << ")\n";
            const auto near = [](const int value, const float expected) { return std::abs(value - expected * 255.0f) <= 3.0f; };
            check(near(centre[0], 0.25f) && near(centre[1], 0.5f) && near(centre[2], 0.75f),
                "a fragment chunk reads the draw's model matrix: the box's position as its colour");
        }

        // The side nearest the camera faces it, whichever way the transform turns the winding.
        box->setEnabled(false);
        auto shaded = std::make_shared<StandardMaterial>();
        shaded->setShaderChunk("forward-fragment-user", kNormalChunk);
        shaded->setTwoSidedLighting(true);
        shaded->setCullMode(CullMode::CULLFACE_NONE);
        auto* turned = addTo(engine->root(), newEntity(engine.get(), "turned"));
        turned->setLocalPosition(0.25f, 0.5f, 0.75f);
        auto* turnedRender = static_cast<RenderComponent*>(turned->addComponent<RenderComponent>());
        turnedRender->addMeshInstance(std::make_unique<MeshInstance>(mesh.get(), shaded.get(), turned));
        const std::pair<Vector3, const char*> scales[] = {{Vector3(1.0f, 1.0f, 1.0f), "a two-sided box is lit from its front"},
            {Vector3(1.0f, 1.0f, -1.0f), "mirrored along z too"}, {Vector3(-1.0f, 1.0f, 1.0f), "along x"},
            {Vector3(-1.0f, -1.0f, -1.0f), "along all three"}, {Vector3(-1.0f, -1.0f, 1.0f), "turned by two negative scales"}};
        for (const auto& [scale, what] : scales) {
            turned->setLocalScale(scale);
            for (int i = 0; i < 3; ++i) {
                engine->update(1.0f / 60.0f);
                engine->render();
            }
            pixels.clear();
            const bool there = colour->read(pixels) && pixels.size() >= static_cast<size_t>(kSize * kSize * 4);
            const uint8_t* centre = there ? pixels.data() + (static_cast<size_t>(kSize / 2) * kSize + kSize / 2) * 4 : nullptr;
            if (centre) std::cout << "  normal (" << int(centre[0]) << ' ' << int(centre[1]) << ' ' << int(centre[2]) << ")\n";
            check(centre && std::abs(centre[0] - 128) <= 3 && std::abs(centre[1] - 128) <= 3 && centre[2] >= 252, what);
        }
        engine->destroy();
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("fragment model");
}

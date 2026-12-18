// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.12.2026
//
// The picker's asynchronous queries on this build's real device: after prepareAsync, a selection
// and a world point read back without blocking agree with the synchronous ones; a query whose
// buffer is redrawn before its frame ends answers nothing; a destroyed picker's query is never
// answered. Label `gpu`.
// This executable carries the metal-cpp implementation unit.
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/graphics/picker.h"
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
    SDL_Window* window = SDL_CreateWindow("picker-async", 64, 64, flags);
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
            return finish("picker async");
        }
        auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem>(device);

        TextureOptions colourOptions;
        colourOptions.name = "picker-async-colour";
        colourOptions.width = kSize;
        colourOptions.height = kSize;
        colourOptions.format = PixelFormat::PIXELFORMAT_RGBA8;
        colourOptions.mipmaps = false;
        auto colour = std::make_shared<Texture>(device.get(), colourOptions);
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = colour.get();
        targetOptions.name = "picker-async-target";
        const auto target = device->createRenderTarget(targetOptions);

        // A unit box at the origin, seen head-on from 4 units away: it covers the middle, not the corners.
        auto* cameraEntity = addTo(engine->root(), newEntity(engine.get(), "camera"));
        cameraEntity->setLocalPosition(0.0f, 0.0f, 4.0f);
        auto* camera = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());
        camera->camera()->setRenderTarget(target);
        camera->camera()->setAspectRatio(1.0f);

        auto material = std::make_shared<StandardMaterial>();
        const auto mesh = createMeshFromGeometry(device, createBoxGeometry());
        auto* box = addTo(engine->root(), newEntity(engine.get(), "box"));
        auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
        render->addMeshInstance(std::make_unique<MeshInstance>(mesh.get(), material.get(), box));
        MeshInstance* boxInstance = render->meshInstances().front();

        engine->setDeferUnreadyDraws(false);
        engine->start();
        const auto frames = [&](const int count) {
            for (int i = 0; i < count; ++i) {
                engine->update(1.0f / 60.0f);
                engine->render();
            }
        };
        frames(3);

        const int mid = kSize / 2;
        Picker picker(engine.get(), kSize, kSize, /*depth*/ true);
        picker.prepare(camera, engine->scene().get());
        const auto syncPoint = picker.getWorldPoint(mid, mid);
        check(picker.usesIdBuffer() && picker.getSelectionSingle(mid, mid) == boxInstance &&
            picker.getSelectionSingle(1, 1) == nullptr && syncPoint.has_value(),
            "the synchronous picker finds the box in the middle and nothing in a corner");

        std::cout << "asynchronous queries\n";
        picker.prepareAsync(camera, engine->scene().get());
        check(!picker.usesIdBuffer(), "prepareAsync reads nothing back");
        int answers = 0;
        std::vector<MeshInstance*> middle, corner, whole;
        std::optional<Vector3> point, cornerPoint = Vector3(0.0f);
        picker.getSelectionAsync(mid, mid, 1, 1, [&](const std::vector<MeshInstance*>& s) { ++answers; middle = s; });
        picker.getSelectionAsync(1, 1, 1, 1, [&](const std::vector<MeshInstance*>& s) { ++answers; corner = s; });
        picker.getSelectionAsync(0, 0, kSize, kSize, [&](const std::vector<MeshInstance*>& s) { ++answers; whole = s; });
        picker.getWorldPointAsync(mid, mid, [&](const std::optional<Vector3>& p) { ++answers; point = p; });
        picker.getWorldPointAsync(1, 1, [&](const std::optional<Vector3>& p) { ++answers; cornerPoint = p; });
        check(answers == 0, "nothing is answered before a frame ends");
        for (int i = 0; i < 10 && answers < 5; ++i) {
            frames(1);
        }
        check(answers == 5, "every query is answered within a few frames");
        check(middle == std::vector<MeshInstance*>{boxInstance} && corner.empty() &&
            whole == std::vector<MeshInstance*>{boxInstance},
            "the selections are the box in the middle, nothing in a corner, the box once over the whole buffer");
        if (check(point.has_value() && syncPoint.has_value(), "the world point is answered")) {
            std::cout << "    async " << point->getX() << ' ' << point->getY() << ' ' << point->getZ()
                      << ", sync " << syncPoint->getX() << ' ' << syncPoint->getY() << ' ' << syncPoint->getZ() << '\n';
            check((*point - *syncPoint).length() < 1e-5f && near(point->getZ(), 0.5f, 1e-3f),
                "and is the synchronous one, on the box's near face");
        }
        check(!cornerPoint.has_value(), "the far plane gives no world point");

        std::cout << "a buffer redrawn before the query is staged\n";
        {
            int staleAnswers = 0;
            std::vector<MeshInstance*> stale{boxInstance}, fresh;
            picker.prepareAsync(camera, engine->scene().get());
            picker.getSelectionAsync(mid, mid, 1, 1, [&](const std::vector<MeshInstance*>& s) { ++staleAnswers; stale = s; });
            picker.prepareAsync(camera, engine->scene().get());
            picker.getSelectionAsync(mid, mid, 1, 1, [&](const std::vector<MeshInstance*>& s) { ++staleAnswers; fresh = s; });
            for (int i = 0; i < 10 && staleAnswers < 2; ++i) {
                frames(1);
            }
            check(staleAnswers == 2 && stale.empty() && fresh == std::vector<MeshInstance*>{boxInstance},
                "the earlier query answers nothing, the later one the box");
        }

        std::cout << "a picker destroyed with a query in flight\n";
        {
            bool answered = false;
            {
                Picker shortLived(engine.get(), kSize, kSize);
                shortLived.prepareAsync(camera, engine->scene().get());
                shortLived.getSelectionAsync(mid, mid, 1, 1, [&](const std::vector<MeshInstance*>&) { answered = true; });
            }
            frames(6);
            check(!answered, "its callback is never called");
        }
        engine->destroy();
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("picker async");
}

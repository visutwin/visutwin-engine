// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 23.12.2026
//
// Wide-line widths on this build's real device: a pixel width is the camera's viewport pixels
// whatever part of the target it draws into, and a world-space width does not depend on the
// camera's rotation. Label `gpu`.
// This executable carries the metal-cpp implementation unit.
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "core/math/color.h"
#include "core/math/vector4.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/render/renderComponentSystem.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "scene/graphics/wideLine.h"
#include "scene/graphics/wideLineRenderer.h"
#include "support/check.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    constexpr int kSize = 128;

    /// The red pixels along row `y`, or along column `x` when `y` is negative; -1 without a read-back.
    int covered(Texture& texture, const int x, const int y)
    {
        std::vector<uint8_t> pixels;
        if (!texture.read(pixels) || pixels.size() != static_cast<size_t>(kSize) * kSize * 4) {
            return -1;
        }
        int count = 0;
        for (int i = 0; i < kSize; ++i) {
            const int px = y < 0 ? x : i;
            const int py = y < 0 ? i : y;
            count += pixels[(static_cast<size_t>(py) * kSize + px) * 4] > 128 ? 1 : 0;
        }
        return count;
    }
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
    SDL_Window* window = SDL_CreateWindow("wide-line", 64, 64, flags);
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
            return finish("wide line gpu");
        }
        auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem>(device);

        TextureOptions colourOptions;
        colourOptions.name = "wide-line-colour";
        colourOptions.width = kSize;
        colourOptions.height = kSize;
        colourOptions.format = PixelFormat::PIXELFORMAT_RGBA8;
        colourOptions.mipmaps = false;
        auto colour = std::make_shared<Texture>(device.get(), colourOptions);
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = colour.get();
        targetOptions.name = "wide-line-target";
        const auto target = device->createRenderTarget(targetOptions);

        auto* cameraEntity = addTo(engine->root(), newEntity(engine.get(), "camera"));
        cameraEntity->setLocalPosition(0.0f, 0.0f, 4.0f);
        auto* camera = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());
        camera->camera()->setRenderTarget(target);
        camera->camera()->setClearColor(Color(0.0f, 0.0f, 0.0f, 1.0f));

        engine->setDeferUnreadyDraws(false);
        engine->start();
        const auto frames = [&](const int count) {
            for (int i = 0; i < count; ++i) {
                engine->update(1.0f / 60.0f);
                engine->render();
            }
        };

        {
            WideLine line;
            WideLineRenderer lines(engine.get(), device);
            lines.add(&line);
            const auto show = [&](const std::vector<float>& positions, const float width, const LineWidthUnits units) {
                line.setPoints(positions);
                line.setColors({1.0f, 0.0f, 0.0f});
                line.setWidths({width});
                lines.setWidthUnits(units);
                lines.update();
                frames(3);
            };
            const std::vector<float> vertical = {0.0f, -1.0f, 0.0f, 0.0f, 1.0f, 0.0f};
            const std::vector<float> horizontal = {-1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};

            struct Rect { const char* name; Vector4 rect; int midX; int midY; };
            for (const Rect& r : {Rect{"the whole target", Vector4(0.0f, 0.0f, 1.0f, 1.0f), 64, 64},
                     Rect{"the left half", Vector4(0.0f, 0.0f, 0.5f, 1.0f), 32, 64}}) {
                camera->camera()->setRect(r.rect);
                show(vertical, 16.0f, LineWidthUnits::Pixels);
                const int across = covered(*colour, 0, r.midY);
                show(horizontal, 16.0f, LineWidthUnits::Pixels);
                const int down = covered(*colour, r.midX, -1);
                check(std::abs(across - 16) <= 1 && std::abs(down - 16) <= 1, std::string("in ") + r.name +
                    " a 16 pixel line is 16 wide: " + std::to_string(across) + ", " + std::to_string(down));
            }

            // One world unit across, seen from 4 away straight on and from 60 degrees above.
            camera->camera()->setRect(Vector4(0.0f, 0.0f, 1.0f, 1.0f));
            const float fov = camera->camera()->fov() * 3.14159265f / 180.0f;
            const float expected = static_cast<float>(kSize) * 0.5f / std::tan(fov * 0.5f) / 4.0f;
            for (const float pitch : {0.0f, 60.0f}) {
                const float angle = pitch * 3.14159265f / 180.0f;
                cameraEntity->setLocalPosition(0.0f, 4.0f * std::sin(angle), 4.0f * std::cos(angle));
                cameraEntity->setLocalEulerAngles(-pitch, 0.0f, 0.0f);
                show(horizontal, 1.0f, LineWidthUnits::World);
                const int down = covered(*colour, 64, -1);
                check(std::abs(static_cast<float>(down) - expected) <= 1.5f, "a world unit from a pitch of " +
                    std::to_string(pitch) + " covers " + std::to_string(down) + ", expected " + std::to_string(expected));
            }
        }
        engine->destroy();
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("wide line gpu");
}

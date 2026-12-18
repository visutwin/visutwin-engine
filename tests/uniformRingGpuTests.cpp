// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.12.2026
//
// FrameStats::uniformRing on this build's real device: a small scene uses part of the ring's
// room; thousands of draws added at once outgrow it, which the growth count, the larger room and
// the peak report, and the frame that outgrew it draws every one of them. Label `gpu`.
// This executable carries the metal-cpp implementation unit.
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/applicationStats.h"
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
    SDL_Window* window = SDL_CreateWindow("uniform-ring", 64, 64, flags);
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
            return finish("uniform ring");
        }
        auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem>(device);

        TextureOptions colourOptions;
        colourOptions.name = "uniform-ring-colour";
        colourOptions.width = kSize;
        colourOptions.height = kSize;
        colourOptions.format = PixelFormat::PIXELFORMAT_RGBA8;
        colourOptions.mipmaps = false;
        auto colour = std::make_shared<Texture>(device.get(), colourOptions);
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = colour.get();
        targetOptions.name = "uniform-ring-target";
        const auto target = device->createRenderTarget(targetOptions);

        auto* cameraEntity = addTo(engine->root(), newEntity(engine.get(), "camera"));
        cameraEntity->setLocalPosition(0.0f, 0.0f, 40.0f);
        auto* camera = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());
        camera->camera()->setRenderTarget(target);
        camera->camera()->setAspectRatio(1.0f);

        // A material each: draws sharing one share its uniforms' slot on Metal.
        std::vector<std::shared_ptr<StandardMaterial>> materials;
        const auto mesh = createMeshFromGeometry(device, createBoxGeometry());
        const auto addBoxes = [&](const int count) {
            for (int i = 0; i < count; ++i) {
                auto* box = addTo(engine->root(), newEntity(engine.get(), "box"));
                box->setLocalPosition(static_cast<float>(i % 100) * 0.2f - 10.0f, static_cast<float>(i / 100) * 0.2f - 10.0f, 0.0f);
                auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
                materials.push_back(std::make_shared<StandardMaterial>());
                render->addMeshInstance(std::make_unique<MeshInstance>(mesh.get(), materials.back().get(), box));
            }
        };
        addBoxes(4);

        engine->setDeferUnreadyDraws(false);
        engine->start();
        const auto frames = [&](const int count) {
            for (int i = 0; i < count; ++i) {
                engine->update(1.0f / 60.0f);
                engine->render();
            }
            return engine->stats()->frame();
        };
        const auto print = [](const char* what, const UniformRingStats& ring) {
            std::cout << "    " << what << ": used " << ring.usedBytes << " of " << ring.capacityBytes << " bytes, peak "
                      << ring.peakBytes << ", growths " << ring.growths << ", overflow frames " << ring.overflowFrames << '\n';
        };
        // A ring a backend does not keep reads zero and passes.
        const auto sane = [](const UniformRingStats& ring) {
            return ring.usedBytes <= ring.capacityBytes && ring.peakBytes >= ring.usedBytes;
        };

        std::cout << "4 boxes\n";
        const FrameStats small = frames(4);
        print("uniform ring", small.uniformRing);
        print("transform ring", small.transformRing);
        check(small.uniformRing.capacityBytes > 0 && small.uniformRing.usedBytes > 0 && sane(small.uniformRing) &&
            sane(small.transformRing), "a small scene uses part of the ring's room");
        check(small.uniformRing.growths == 0 && small.uniformRing.overflowFrames == 0 &&
            small.transformRing.growths == 0, "with nothing grown or left out");
        if (backend == Backend::Metal) {
            check(small.transformRing.usedBytes > 0, "Metal reports its transform ring too");
        } else {
            check(small.transformRing.capacityBytes == 0, "Vulkan keeps no transform ring");
        }

        // More draws than the uniform ring starts with room for.
        // What one more box costs, apart from the frame's fixed share.
        addBoxes(16);
        const uint64_t twenty = frames(3).uniformRing.usedBytes;
        const uint64_t perBox = twenty > small.uniformRing.usedBytes ? (twenty - small.uniformRing.usedBytes) / 16 : 0;
        const int extra = perBox > 0 ? static_cast<int>(small.uniformRing.capacityBytes / perBox) + 500 : 12000;
        addBoxes(extra);
        std::cout << (extra + 20) << " boxes\n";
        // The frame that outgrows the ring, then the frames after it has grown: the same image.
        const FrameStats outgrowing = frames(1);
        std::vector<uint8_t> first;
        const bool readFirst = colour->read(first);
        const FrameStats large = frames(3);
        std::vector<uint8_t> later;
        const bool readLater = colour->read(later);
        size_t covered = 0;
        for (size_t i = 0; i + 3 < later.size(); i += 4) {
            covered += later[i] != later[0] || later[i + 1] != later[1] || later[i + 2] != later[2] ? 1 : 0;
        }
        std::cout << "    " << covered << " of " << later.size() / 4 << " pixels drawn\n";
        check(readFirst && readLater && covered > 0 && first == later,
            "the frame that outgrew the ring drew every box, as the frames after it");
        print("uniform ring", large.uniformRing);
        print("transform ring", large.transformRing);
        check(large.uniformRing.growths >= 1 && large.uniformRing.capacityBytes > small.uniformRing.capacityBytes,
            "outgrown, the ring reports its growth and its larger room");
        check(large.uniformRing.usedBytes > small.uniformRing.capacityBytes && sane(large.uniformRing) &&
            sane(large.transformRing), "the frame's use fits the new room and the peak follows it");
        if (backend == Backend::Vulkan) {
            check(outgrowing.uniformRing.overflowFrames == 1 && large.uniformRing.overflowFrames == 1,
                "Vulkan reports the one frame that spilled into a larger buffer");
        } else {
            check(large.uniformRing.overflowFrames == 0, "Metal grows in place and counts no spill");
        }
        const FrameStats steady = frames(2);
        check(steady.uniformRing.growths == large.uniformRing.growths &&
            steady.uniformRing.overflowFrames == large.uniformRing.overflowFrames,
            "and a steady scene grows and overflows no further");
        engine->destroy();
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("uniform ring");
}

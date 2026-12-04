// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// A two-phase GPU occlusion cull through the engine on this build's real device, for a camera
// without a camera frame rendering into a texture read back each frame. A red occluder hides a
// grid of GPU-culled green instances; when it is switched off, the instances must be drawn in that
// same frame (the late pass: the graph-build cull still tests the previous frame's pyramid, which
// holds the occluder). With the second phase off they appear a frame later.
// Label `gpu`. This executable carries the metal-cpp implementation unit.
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <cstring>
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
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/instanceCuller.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"
#include "support/check.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    constexpr int kSize = 128;

    /// Pixels where `channel` is bright and the other two dark.
    int countColour(Texture* texture, const int channel)
    {
        std::vector<uint8_t> pixels;
        if (!texture || !texture->read(pixels) || pixels.size() < static_cast<size_t>(kSize * kSize * 4)) {
            return -1;
        }
        int count = 0;
        for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
            bool match = pixels[i + channel] > 160;
            for (int other = 0; other < 3; ++other) {
                match = match && (other == channel || pixels[i + other] < 90);
            }
            count += match ? 1 : 0;
        }
        return count;
    }

    std::shared_ptr<StandardMaterial> emissive(const Color& colour)
    {
        auto material = std::make_shared<StandardMaterial>();
        material->setDiffuse(Color(0.0f, 0.0f, 0.0f, 1.0f));
        material->setEmissive(colour);
        material->setUnlit(true);
        return material;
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
    SDL_Window* window = SDL_CreateWindow("occlusion-two-phase", 64, 64, flags);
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
        check(device != nullptr, std::string("a ") + backendName(backend) + " device is created");
        if (!device || !device->supportsGpuInstanceCulling()) {
            std::cout << "no GPU instance culling on this device: skipped\n";
            return finish("occlusion two-phase");
        }

        auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem>(device);

        // The camera renders into a texture with a depth texture (its depth grab's source).
        TextureOptions colourOptions;
        colourOptions.name = "two-phase-colour";
        colourOptions.width = kSize;
        colourOptions.height = kSize;
        colourOptions.format = PixelFormat::PIXELFORMAT_RGBA8;
        colourOptions.mipmaps = false;
        auto colour = std::make_shared<Texture>(device.get(), colourOptions);
        TextureOptions depthOptions = colourOptions;
        depthOptions.name = "two-phase-depth";
        depthOptions.format = PixelFormat::PIXELFORMAT_DEPTH;
        auto depth = std::make_shared<Texture>(device.get(), depthOptions);
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = colour.get();
        targetOptions.depthBuffer = depth.get();
        targetOptions.name = "two-phase-target";
        const auto target = device->createRenderTarget(targetOptions);

        auto* cameraEntity = addTo(engine->root(), newEntity(engine.get(), "camera"));
        auto* cameraComponent = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());
        Camera* camera = cameraComponent->camera();
        camera->setClearColor(Color(0.0f, 0.0f, 1.0f, 1.0f));
        camera->setFov(60.0f);
        camera->setNearClip(0.5f);
        camera->setFarClip(100.0f);
        camera->setRenderTarget(target);
        cameraComponent->requestHiZ(true);

        // The occluder: a red box 5 units ahead, over NDC -0.52..0.52.
        const auto red = emissive(Color(1.0f, 0.0f, 0.0f, 1.0f));
        auto* occluder = addTo(engine->root(), newEntity(engine.get(), "occluder"));
        occluder->setPosition(0.0f, 0.0f, -5.0f);
        occluder->setLocalScale(3.0f, 3.0f, 0.5f);
        auto* occluderRender = static_cast<RenderComponent*>(occluder->addComponent<RenderComponent>());
        occluderRender->setType("box");
        occluderRender->setMaterial(red.get());

        // 9 green boxes (size 2) 20 units ahead, within NDC -0.35..0.35: all behind the occluder.
        const auto green = emissive(Color(0.0f, 1.0f, 0.0f, 1.0f));
        const auto mesh = createMeshFromGeometry(device, createBoxGeometry());
        auto* holder = addTo(engine->root(), newEntity(engine.get(), "instances"));
        auto* render = static_cast<RenderComponent*>(holder->addComponent<RenderComponent>());
        auto* meshInstance = render->addMeshInstance(std::make_unique<MeshInstance>(mesh.get(), green.get(), holder));
        constexpr int kCount = 9;
        VertexBufferOptions records;
        records.data.resize(kCount * 80);
        for (int i = 0; i < kCount; ++i) {
            float record[20] = {};
            record[0] = record[5] = record[10] = 2.0f;
            record[15] = 1.0f;
            record[12] = static_cast<float>(i % 3 - 1) * 3.0f;
            record[13] = static_cast<float>(i / 3 - 1) * 3.0f;
            record[14] = -20.0f;
            // Metal draws the instance colour, Vulkan the material's: green either way.
            record[17] = record[19] = 1.0f;
            std::memcpy(records.data.data() + i * 80, record, sizeof(record));
        }
        meshInstance->setInstancing(device->createVertexBuffer(VertexFormat::colorInstancingFormat(), kCount, records),
            kCount);
        meshInstance->enableGpuInstanceCulling(device.get(), 1.8f);
        meshInstance->setGpuOcclusionCulling(true);

        engine->setDeferUnreadyDraws(false);
        engine->start();
        const auto frame = [&] {
            engine->update(1.0f / 60.0f);
            engine->render();
        };
        // The first and the late phase's visible counts of this frame.
        const auto counts = [&] {
            const int version = device->renderVersion();
            const auto* output = meshInstance->culledOutput(camera, version);
            const auto* late = meshInstance->lateCulledOutput(camera, version);
            return std::pair{output ? static_cast<int>(output->culler->visibleCountReadback()) : -1,
                late ? static_cast<int>(late->culler->visibleCountReadback(0, true)) : -1};
        };

        std::cout << "\noccluder in place\n";
        for (int i = 0; i < 3; ++i) {
            frame();
        }
        const int occludedGreen = countColour(colour.get(), 1);
        const auto [hiddenFirst, hiddenLate] = counts();
        check(countColour(colour.get(), 0) > 1000, "the occluder is drawn");
        check(occludedGreen == 0, "no instance shows behind it: " + std::to_string(occludedGreen));
        check(hiddenFirst == 0, "the first phase drops all 9 against last frame's pyramid: " +
            std::to_string(hiddenFirst) + " kept");
        check(camera->occlusionRejectedVersion() == device->renderVersion(),
            "and marks them for the second phase this frame");
        check(hiddenLate == 0, "the late phase keeps none against this frame's: " + std::to_string(hiddenLate));

        std::cout << "\noccluder switched off\n";
        occluder->setEnabled(false);
        frame();
        const int revealedGreen = countColour(colour.get(), 1);
        const auto [revealedFirst, revealedLate] = counts();
        check(revealedFirst == 0, "the first phase still drops them, against the pyramid holding the occluder: " +
            std::to_string(revealedFirst) + " kept");
        check(revealedLate == kCount, "the late phase finds all 9 in this frame's pyramid: " +
            std::to_string(revealedLate));
        check(revealedGreen > 100, "and they are drawn in the frame the occluder went: " +
            std::to_string(revealedGreen) + " green pixels");
        frame();
        const auto [nextFirst, nextLate] = counts();
        const int nextGreen = countColour(colour.get(), 1);
        check(nextFirst == kCount && nextGreen == revealedGreen,
            "the next frame the first phase keeps them and the frame is the same: " + std::to_string(nextFirst) +
            " kept, " + std::to_string(nextGreen) + " green pixels");
        check(nextLate == -1 || nextLate == 0, "and no late pass draws anything: " + std::to_string(nextLate));

        std::cout << "\nwith the second phase off\n";
        occluder->setEnabled(true);
        for (int i = 0; i < 3; ++i) {
            frame();
        }
        camera->setGpuOcclusionSecondPhase(false);
        occluder->setEnabled(false);
        frame();
        check(countColour(colour.get(), 1) == 0, "the instances are missing in the frame the occluder went");
        frame();
        check(countColour(colour.get(), 1) == revealedGreen, "and drawn a frame later");
        camera->setGpuOcclusionSecondPhase(true);

        engine->destroy();
    }

    if (renderer) {
        SDL_DestroyRenderer(renderer);
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("occlusion two-phase");
}

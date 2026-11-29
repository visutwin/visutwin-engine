// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
// The motion program on a real device of this build's backend, through the draw the
// motion-vector pass makes (drawMotionVectors). A box is drawn into an RGBA16F map over a
// cleared depth, frame after frame, under a view-projection written by hand so the answer is
// closed-form: the world's x and y are NDC scaled by a half.
//   - the frame a box is first seen in draws nothing, and so does one in which it stands still;
//   - moved by (0.4, 0.2) in the world, it writes (0.1, -0.05) on its pixels: half of that in
//     NDC, half again in UV, v down; alpha 1 there and 0 on the pixels it does not cover;
//   - the previous frame's jitter and this frame's, folded into the previous matrix, shift the
//     value by their difference;
//   - behind a nearer depth already in the map's depth buffer, it writes nothing.
//
// It needs a GPU and a window, so it carries the `gpu` label, which the CI test presets
// exclude; run it with `ctest --preset gpu` (or `ctest -L gpu` in a Vulkan build).
//
// The metal-cpp *_PRIVATE_IMPLEMENTATION translation unit of this executable: a program
// linking the static engine supplies it (see examples/exampleApp.cpp).
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "core/math/color.h"
#include "core/math/halfFloat.h"
#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "framework/components/render/primitiveGeometry.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/renderPass.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "scene/graphNode.h"
#include "scene/graphics/renderPassMotionVectors.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/renderer/motionVectorDraw.h"
#include "scene/shader-lib/programLibrary.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    constexpr uint32_t kSize = 64;

    struct Texel
    {
        float x = 0.0f;
        float y = 0.0f;
        float written = -1.0f;
    };

    std::string describe(const Texel& texel)
    {
        return "(" + std::to_string(texel.x) + ", " + std::to_string(texel.y) + ", written " +
            std::to_string(texel.written) + ")";
    }

    bool near(const Texel& texel, const float x, const float y)
    {
        return texel.written == 1.0f && std::abs(texel.x - x) <= 2e-3f && std::abs(texel.y - y) <= 2e-3f;
    }
}

int main()
{
    std::cout << std::unitbuf;
    const Backend backend = defaultBackend();
    if (backend == Backend::Metal) {
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "metal");
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << '\n';
        return 1;
    }
    const SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | (backend == Backend::Vulkan ? SDL_WINDOW_VULKAN : SDL_WINDOW_METAL);
    SDL_Window* window = SDL_CreateWindow("motion-vectors", 64, 64, flags);
    SDL_Renderer* renderer = backend == Backend::Metal ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!window || (backend == Backend::Metal && !renderer)) {
        std::cerr << "window or renderer failed: " << SDL_GetError() << '\n';
        return 1;
    }

    {
        GraphicsDeviceOptions options;
        options.backend = backend;
        options.window = window;
        if (renderer) {
            options.swapChain = SDL_GetRenderMetalLayer(renderer);
        }
        std::shared_ptr<GraphicsDevice> device = createGraphicsDevice(options);
        check(device != nullptr, std::string("a ") + backendName(backend) + " device is created");
        if (!device) {
            return 1;
        }
        // An engine sets the device's library; here the test does.
        setProgramLibrary(device, std::make_shared<ProgramLibrary>(device));
        const auto programLibrary = getProgramLibrary(device);
        check(programLibrary && programLibrary->getMotionShader() != nullptr, "the motion program has a plain variant");
        if (!programLibrary || !programLibrary->getMotionShader()) {
            return 1;
        }

        TextureOptions colorOptions;
        colorOptions.name = "motion-test-map";
        colorOptions.width = kSize;
        colorOptions.height = kSize;
        colorOptions.format = PixelFormat::PIXELFORMAT_RGBA16F;
        colorOptions.mipmaps = false;
        auto map = std::make_unique<Texture>(device.get(), colorOptions);
        TextureOptions depthOptions;
        depthOptions.name = "motion-test-depth";
        depthOptions.width = kSize;
        depthOptions.height = kSize;
        depthOptions.format = PixelFormat::PIXELFORMAT_DEPTH;
        depthOptions.mipmaps = false;
        auto depth = std::make_unique<Texture>(device.get(), depthOptions);
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = map.get();
        targetOptions.depthBuffer = depth.get();
        targetOptions.depth = true;
        targetOptions.name = "motion-test-target";
        const auto target = device->createRenderTarget(targetOptions);

        // A unit box at the origin: x and y in [-0.5, 0.5], which this projection draws over
        // NDC [-0.25, 0.25], with z between -0.05 and 0.05 (depth just either side of 0.5).
        const auto mesh = createMeshFromGeometry(device, createBoxGeometry());
        check(mesh != nullptr, "a box mesh is created");
        if (!mesh) {
            return 1;
        }
        GraphNode node;
        MeshInstance box(mesh.get(), nullptr, &node);
        Matrix4 viewProjection = Matrix4::identity();
        viewProjection.setElement(0, 0, 0.5f);
        viewProjection.setElement(1, 1, 0.5f);
        viewProjection.setElement(2, 2, 0.1f);

        const std::shared_ptr<GraphicsDevice> shared(device.get(), [](GraphicsDevice*) {});
        const auto noWrite = [] {
            auto state = std::make_shared<DepthState>();
            state->setDepthWrite(false);
            return state;
        }();

        // One frame of the pass; `clearDepth` is what the scene depth holds everywhere.
        int draws = 0;
        const auto frame = [&](const std::array<float, 4>& jitters, const float clearDepth) {
            device->frameStart();
            RenderPass pass(shared);
            pass.init(target);
            const Color notMoved(0.0f, 0.0f, 0.0f, 0.0f);
            pass.setClearColor(&notMoved);
            pass.setClearDepth(&clearDepth);
            device->startRenderPass(&pass);
            device->setBlendState(BlendState::noBlend());
            device->setDepthState(noWrite);
            device->setDepthBias(RenderPassMotionVectors::kDepthBias, RenderPassMotionVectors::kDepthBiasSlope, 0.0f);
            MotionVectorView view;
            view.viewProjection = viewProjection;
            view.previousClipFromWorld = motionPreviousClipFromWorld(viewProjection, jitters);
            view.frame = device->renderVersion();
            draws = drawMotionVectors(device.get(), programLibrary.get(), &box, view, nullptr) ? 1 : 0;
            device->setDepthBias(0.0f, 0.0f, 0.0f);
            device->endRenderPass(&pass);
            device->frameEnd();
        };
        const auto texelAt = [&](const float u, const float v) -> Texel {
            std::vector<uint8_t> bytes;
            if (!map->read(bytes) || bytes.size() != static_cast<size_t>(kSize) * kSize * 8) {
                return {};
            }
            const auto x = static_cast<size_t>(u * kSize);
            const auto y = static_cast<size_t>(v * kSize);
            uint16_t half[4];
            std::memcpy(half, bytes.data() + (y * kSize + x) * 8, sizeof(half));
            return {halfToFloat(half[0]), halfToFloat(half[1]), halfToFloat(half[3])};
        };
        const std::array<float, 4> noJitter{0.0f, 0.0f, 0.0f, 0.0f};

        frame(noJitter, 1.0f);
        check(draws == 0, "the frame a box is first seen in draws nothing");
        frame(noJitter, 1.0f);
        check(draws == 0, "nor does a frame in which it stands still");
        const Texel still = texelAt(0.5f, 0.5f);
        check(still.written == 0.0f, "and its pixels keep the clear: " + describe(still));

        // Moved to (0.4, 0.2): NDC (0.2, 0.1), so its centre is at uv (0.6, 0.45).
        node.setLocalPosition(Vector3(0.4f, 0.2f, 0.0f));
        frame(noJitter, 1.0f);
        check(draws == 1, "moved, it is drawn");
        const Texel moved = texelAt(0.6f, 0.45f);
        check(near(moved, 0.1f, -0.05f), "and writes (0.1, -0.05), its motion in UV with v down: " + describe(moved));
        const Texel outside = texelAt(0.1f, 0.1f);
        check(outside.written == 0.0f, "a pixel it does not cover keeps the clear: " + describe(outside));

        // The same move back, under jitter: the previous matrix carries (previous - current)
        // in NDC, so the value moves by half of that in u and minus half in v.
        node.setLocalPosition(Vector3(0.0f, 0.0f, 0.0f));
        frame({0.02f, 0.04f, 0.06f, -0.02f}, 1.0f);
        const Texel jittered = texelAt(0.5f, 0.5f);
        check(near(jittered, -0.1f - 0.02f, 0.05f - 0.03f),
            "both frames' jitter is taken out through the previous matrix, (-0.12, 0.02): " + describe(jittered));

        // The scene depth is nearer than the box everywhere: nothing of it is the visible surface.
        node.setLocalPosition(Vector3(0.4f, 0.2f, 0.0f));
        frame(noJitter, 0.1f);
        const Texel hidden = texelAt(0.6f, 0.45f);
        check(draws == 1 && hidden.written == 0.0f, "behind a nearer scene depth it writes nothing: " + describe(hidden));

        releaseProgramLibrary(device.get());
    }

    if (renderer) {
        SDL_DestroyRenderer(renderer);
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("motion vectors gpu");
}

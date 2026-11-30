// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
// The gaussian splat GPU sort (GSplatGpuSorter, the program `gsplat-sort`) on a real device of
// this build's backend: 6,000 splat centres on a lattice whose depths and bins are exact in
// float, sorted for a camera looking down +z through a matrix written by hand, then the order
// buffer and the indirect draw's arguments read back.
//   - the instance count is the number of centres inside the cull limit, and the other
//     arguments are the draw's;
//   - the order is exactly a stable sort of those centres by bin, farthest first: every bin
//     here holds fewer splats than the kernels put in index order, so nothing is left to the
//     order the threads ran in;
//   - a second sort of the same view in a later frame gives the same order.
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "core/shape/boundingBox.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/gsplat/gsplatGpuSorter.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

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
    SDL_Window* window = SDL_CreateWindow("gsplat-gpu-sort", 64, 64, flags);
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
        if (!device->supportsCompute()) {
            std::cout << "  the device has no compute: nothing to test\n";
            return finish("gsplat gpu sort");
        }

        // Centres on a lattice: x in eighths either side of the cull limit, z in eighths over
        // 32 units, many centres per depth.
        constexpr uint32_t kCount = 6000;
        constexpr uint32_t kWords = 10;
        std::vector<Vector3> centers(kCount);
        std::vector<uint32_t> words(static_cast<size_t>(kCount) * kWords, 0u);
        uint32_t seed = 12345u;
        const auto next = [&seed] {
            seed = seed * 1664525u + 1013904223u;
            return seed >> 8;
        };
        for (uint32_t i = 0; i < kCount; ++i) {
            const float x = static_cast<float>(static_cast<int>(next() % 512u) - 256) * 0.125f;   // -32 .. 31.875
            const float y = static_cast<float>(static_cast<int>(next() % 64u) - 32) * 0.125f;
            const float z = static_cast<float>(next() % 256u) * 0.125f - 16.0f;                    // -16 .. 15.875
            centers[i] = Vector3(x, y, z);
            const float xyz[3] = {x, y, z};
            std::memcpy(&words[static_cast<size_t>(i) * kWords], xyz, sizeof(xyz));
        }
        auto format = std::make_shared<VertexFormat>(static_cast<int>(sizeof(uint32_t) * kWords), true, false);
        VertexBufferOptions bufferOptions;
        bufferOptions.data.resize(words.size() * sizeof(uint32_t));
        std::memcpy(bufferOptions.data.data(), words.data(), bufferOptions.data.size());
        const auto splats = device->createVertexBuffer(format, static_cast<int>(kCount), bufferOptions);
        check(splats != nullptr, "a splat buffer is created");
        if (!splats) {
            return 1;
        }

        // Clip = (x / 8, y / 8, z / 32, 1): a centre is kept while |x| / 8 is within the limit.
        Matrix4 clipFromLocal = Matrix4::identity();
        clipFromLocal.setElement(0, 0, 0.125f);
        clipFromLocal.setElement(1, 1, 0.125f);
        clipFromLocal.setElement(2, 2, 1.0f / 32.0f);
        const Vector3 direction(0.0f, 0.0f, 1.0f);
        // 64 units of depth over 65,536 bins: 1,024 bins a unit, 128 an eighth.
        const BoundingBox bounds(Vector3(0.0f, 0.0f, 0.0f), Vector3(32.0f, 32.0f, 32.0f));
        const std::array<int32_t, 4> drawMeta{6, 12, 3, 0};

        // The reference: a stable sort of the kept centres by bin.
        std::vector<uint32_t> expected;
        std::vector<uint32_t> bins(kCount, 0u);
        for (uint32_t i = 0; i < kCount; ++i) {
            if (std::fabs(centers[i].getX() * 0.125f) > GSplatGpuSorter::kCullNdc) {
                continue;
            }
            const auto along = static_cast<uint32_t>((centers[i].getZ() + 32.0f) * 1024.0f);
            bins[i] = GSplatGpuSorter::kBins - 1u - std::min(along, GSplatGpuSorter::kBins - 1u);
            expected.push_back(i);
        }
        std::stable_sort(expected.begin(), expected.end(),
            [&bins](const uint32_t a, const uint32_t b) { return bins[a] < bins[b]; });
        check(expected.size() > 1000 && expected.size() < kCount, "the lattice has centres either side of the cull limit");

        GSplatGpuSorter sorter(device.get(), kCount);
        check(sorter.available(), "the sort's kernels are created");
        if (!sorter.available()) {
            return 1;
        }
        // The sorter keys its results on the camera's address and never reads through it.
        int cameraKey = 0;
        const auto* camera = reinterpret_cast<const Camera*>(&cameraKey);

        const auto sortFrame = [&](std::vector<uint32_t>& order, std::array<uint32_t, 5>& args) {
            device->frameStart();
            const GSplatGpuSorter::View* view = sorter.sort(camera, splats, clipFromLocal, direction, bounds, drawMeta);
            const int version = device->renderVersion();
            const int slot = view ? view->slot : -1;
            const bool found = view && sorter.viewFor(camera, version) == view;
            device->frameEnd();
            if (!view || slot < 0 || !found) {
                return false;
            }
            order.assign(kCount, 0u);
            return view->order->read(0, order.size() * sizeof(uint32_t), order.data()) &&
                device->indirectDrawBuffer()->read(static_cast<size_t>(slot) * sizeof(args), sizeof(args), args.data());
        };

        std::vector<uint32_t> order;
        std::array<uint32_t, 5> args{};
        check(sortFrame(order, args), "a sort runs and its buffers read back");
        check(args[0] == 6u && args[2] == 12u && args[3] == 3u && args[4] == 0u,
            "the draw's index count, first index and base vertex are written");
        check(args[1] == expected.size(), "the instance count is the centres inside the cull limit: " +
            std::to_string(args[1]) + " of " + std::to_string(expected.size()));
        order.resize(std::min<size_t>(args[1], order.size()));
        size_t firstDifference = order.size();
        for (size_t i = 0; i < std::min(order.size(), expected.size()); ++i) {
            if (order[i] != expected[i]) {
                firstDifference = i;
                break;
            }
        }
        check(order.size() == expected.size() && firstDifference == order.size(),
            "the order is the stable sort by bin, farthest first" + (firstDifference < order.size()
                ? ": place " + std::to_string(firstDifference) + " holds " + std::to_string(order[firstDifference]) +
                  ", expected " + std::to_string(expected[firstDifference]) : std::string()));

        std::vector<uint32_t> again;
        std::array<uint32_t, 5> argsAgain{};
        check(sortFrame(again, argsAgain) && argsAgain[1] == args[1], "the same view sorts again in a later frame");
        again.resize(std::min<size_t>(argsAgain[1], again.size()));
        check(again == order, "to the same order");
    }

    if (renderer) {
        SDL_DestroyRenderer(renderer);
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("gsplat gpu sort");
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// A MultiMesh culled and drawn on the real device. Two meshes (the lower and the upper half of
// cell 0 of a 16-cell strip) with four and three instances, some left of a plane: the multi-mesh
// kernel must write each member's command (its indices, first index, base vertex, first instance
// and visible count) and compact each member's visible instances into its own range, and
// multiDrawIndirect must draw both members from those commands, each instance moved one cell
// right by its instance index, so the cells show which slots each member filled. Label `gpu`.
//
// This executable's metal-cpp implementation unit (see examples/exampleApp.cpp).
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "core/math/color.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/instanceCuller.h"
#include "platform/graphics/renderPass.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/mesh.h"
#include "scene/multiMesh.h"
#include "scene/shader-lib/slangShaders.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    constexpr uint32_t kWidth = 128;
    constexpr uint32_t kHeight = 16;
    constexpr uint32_t kCells = 16;

    // Each instance a cell (an eighth of NDC's width over sixteen cells) to the right, counted from
    // instance 0 of the buffer: the first instance of a command included.
    constexpr const char* kProgram = R"(
import vtquad;
#include "bindings.slang"

struct VSOut { float4 clip : SV_Position; };

[shader("vertex")]
VSOut cellVertex(QuadVertexIn input, uint instance : SV_VulkanInstanceID)
{
    VSOut output;
    output.clip = float4(input.position.x + float(instance) * 0.125, input.position.y, 0.5, 1.0);
    return output;
}

[shader("fragment")]
float4 cellFragment(VSOut input) : SV_Target0
{
    return float4(1.0, 1.0, 1.0, 1.0);
}
)";

    struct Vertex
    {
        float position[3];
        float normal[3];
        float uv0[2];
        float tangent[4];
        float uv1[2];
    };
    static_assert(sizeof(Vertex) == 56);

    struct Record
    {
        float columns[16];
        float color[4];
    };

    /// A quad over cell 0 from y0 to y1 (NDC), indexed, with its CPU copies.
    std::shared_ptr<Mesh> halfCell(GraphicsDevice* device, const float y0, const float y1)
    {
        const float x0 = -1.0f;
        const float x1 = -1.0f + 2.0f / static_cast<float>(kCells);
        std::array<Vertex, 4> corners{};
        const float xs[4] = {x0, x1, x1, x0};
        const float ys[4] = {y0, y0, y1, y1};
        for (int i = 0; i < 4; ++i) {
            corners[i].position[0] = xs[i];
            corners[i].position[1] = ys[i];
            corners[i].normal[2] = 1.0f;
            corners[i].tangent[0] = corners[i].tangent[3] = 1.0f;
        }
        auto format = std::make_shared<VertexFormat>(56, VertexFormat::standardElements(), true, false);
        VertexBufferOptions options;
        options.data.resize(sizeof(corners));
        std::memcpy(options.data.data(), corners.data(), sizeof(corners));
        const std::vector<uint16_t> indices = {0, 1, 2, 0, 2, 3};
        std::vector<uint8_t> indexBytes(indices.size() * sizeof(uint16_t));
        std::memcpy(indexBytes.data(), indices.data(), indexBytes.size());

        auto mesh = std::make_shared<Mesh>();
        mesh->setVertexBuffer(device->createVertexBuffer(format, 4, options));
        mesh->setIndexBuffer(device->createIndexBuffer(INDEXFORMAT_UINT16, 6, indexBytes));
        Primitive primitive;
        primitive.type = PRIMITIVE_TRIANGLES;
        primitive.count = 6;
        primitive.indexed = true;
        mesh->setPrimitive(primitive);
        mesh->setAabb(BoundingBox(Vector3(0.0f, 0.0f, 0.0f), Vector3(0.1f, 0.1f, 0.1f)));
        return mesh;
    }

    /// Per cell: '#' with both halves drawn, 'v' the lower, '^' the upper, '.' neither.
    std::string cells(Texture* color)
    {
        std::vector<uint8_t> pixels;
        if (!color->read(pixels) || pixels.size() != static_cast<size_t>(kWidth) * kHeight * 4) {
            return "unreadable";
        }
        std::string out;
        const auto lit = [&](const uint32_t x, const uint32_t y) {
            return pixels[(static_cast<size_t>(y) * kWidth + x) * 4] > 128;
        };
        for (uint32_t cell = 0; cell < kCells; ++cell) {
            const uint32_t x = cell * (kWidth / kCells) + kWidth / kCells / 2;
            // row 0 is the top of the image (NDC +y)
            const bool upper = lit(x, kHeight / 4);
            const bool lower = lit(x, kHeight * 3 / 4);
            out += upper && lower ? '#' : lower ? 'v' : upper ? '^' : '.';
        }
        return out;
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
    SDL_Window* window = SDL_CreateWindow("multi-mesh", 64, 64, flags);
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
        if (!device->supportsGpuInstanceCulling() || !device->supportsIndirectFirstInstance()) {
            std::cout << "multi-mesh gpu: skipped, the device cannot cull or start a command past instance 0\n";
            return 0;
        }
        const std::shared_ptr<GraphicsDevice> shared(device.get(), [](GraphicsDevice*) {});

        // Member 0, the lower half: instances at x 0, -100, 0, 0 (input 0-3). Member 1, the upper
        // half: x 0, -100, -100 (input 4-6). The plane keeps x >= -5.
        MultiMesh multi(device.get());
        const int lower = multi.addMesh(halfCell(device.get(), -1.0f, 0.0f));
        const int upper = multi.addMesh(halfCell(device.get(), 0.0f, 1.0f));
        for (const float x : {0.0f, -100.0f, 0.0f, 0.0f}) {
            multi.addInstance(lower, Matrix4::translation(Vector3(x, 0.0f, 0.0f)));
        }
        for (const float x : {0.0f, -100.0f, -100.0f}) {
            multi.addInstance(upper, Matrix4::translation(Vector3(x, 0.0f, 0.0f)));
        }
        check(multi.build(), "the MultiMesh builds");

        auto culler = device->createInstanceCuller();
        check(culler != nullptr, "a culler is created");
        if (!culler) {
            return 1;
        }
        MultiCullParams params{};
        const float inside[4] = {0.0f, 0.0f, 0.0f, 1.0e6f};
        for (auto& plane : params.frustumPlanes) {
            std::memcpy(plane, inside, sizeof(inside));
        }
        const float left[4] = {1.0f, 0.0f, 0.0f, 5.0f};
        std::memcpy(params.frustumPlanes[0], left, sizeof(left));
        params.counts[0] = static_cast<uint32_t>(multi.instanceCount());
        params.counts[1] = static_cast<uint32_t>(multi.memberCount());
        params.occlusion[1] = 1.0f;
        culler->cullMulti(multi.instanceBuffer(), multi.drawIdBuffer(), multi.memberBuffer(), params);

        std::cout << "the commands and the compacted instances\n";
        auto argsFormat = std::make_shared<VertexFormat>(20, true, false);
        auto args = device->createVertexBufferFromNativeBuffer(argsFormat, 2, culler->indirectArgsNativeBuffer());
        std::array<uint32_t, 10> commands{};
        check(args && args->read(0, sizeof(commands), commands.data()), "the commands read back");
        check(commands[0] == 6 && commands[1] == 3 && commands[2] == 0 && commands[3] == 0 && commands[4] == 0,
            "member 0: six indices from 0, base vertex 0, three visible from instance 0");
        check(commands[5] == 6 && commands[6] == 1 && commands[7] == 6 && commands[8] == 4 && commands[9] == 4,
            "member 1: six indices from 6, base vertex 4, one visible from instance 4");
        check(culler->visibleCountReadback(0) == 3 && culler->visibleCountReadback(1) == 1,
            "the visible counts read back per command");

        auto compacted = device->createVertexBufferFromNativeBuffer(VertexFormat::colorInstancingFormat(),
            multi.instanceCount(), culler->compactedNativeBuffer());
        std::vector<Record> records(static_cast<size_t>(multi.instanceCount()));
        check(compacted && compacted->read(0, records.size() * sizeof(Record), records.data()),
            "the compacted instances read back");
        // Each record tagged with its input index + 1; member 0's in any order (an atomic append).
        std::vector<int> lowerTags;
        for (int i = 0; i < 3; ++i) {
            lowerTags.push_back(static_cast<int>(records[static_cast<size_t>(i)].columns[3]));
        }
        std::sort(lowerTags.begin(), lowerTags.end());
        check(lowerTags == std::vector<int>{1, 3, 4}, "member 0's range holds its visible inputs 0, 2 and 3");
        check(static_cast<int>(records[4].columns[3]) == 5 && records[4].columns[12] == 0.0f,
            "member 1's range starts at its first instance with its visible input 4");

        std::cout << "one indirect multi-draw\n";
        const auto shader = getOrCreateSlangShaderFromSource(device.get(), "multi-mesh-cells", kProgram);
        check(shader != nullptr, "the cell program compiles");
        if (!shader) {
            return 1;
        }
        TextureOptions colorOptions;
        colorOptions.name = "multi-mesh-color";
        colorOptions.width = kWidth;
        colorOptions.height = kHeight;
        colorOptions.mipmaps = false;
        auto color = std::make_unique<Texture>(device.get(), colorOptions);
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = color.get();
        targetOptions.depth = false;
        targetOptions.name = "multi-mesh-target";
        const auto target = device->createRenderTarget(targetOptions);
        const Color clearColor(0.0f, 0.0f, 0.0f, 1.0f);

        RenderPass pass(shared);
        pass.init(target);
        pass.setClearColor(&clearColor);
        device->setBlendState(BlendState::noBlend());
        device->setDepthState(DepthState::noDepth());
        device->setCullMode(CullMode::CULLFACE_NONE);
        device->frameStart();
        const int indirectBefore = device->frameCounters().multiDrawIndirectCalls;
        device->startRenderPass(&pass);
        device->setMaterial(nullptr);
        device->setVertexBuffer(multi.mesh()->getVertexBuffer());
        device->setShader(shader);
        device->setIndirectDrawBuffer(culler->indirectArgsNativeBuffer());
        device->multiDrawIndirect(multi.mesh()->getPrimitive(), multi.mesh()->getIndexBuffer(), 0, multi.memberCount());
        const int indirectCalls = device->frameCounters().multiDrawIndirectCalls - indirectBefore;
        device->endRenderPass(&pass);
        device->frameEnd();

        const std::string drawn = cells(color.get());
        check(drawn == "vvv.^...........",
            "member 0 fills instances 0-2 (lower halves), member 1 instance 4 (an upper half): " + drawn);
        check(device->supportsMultiDrawIndirect() ? indirectCalls == 1 : indirectCalls == 0,
            "issued as " + std::to_string(indirectCalls) + " multi-draw call(s), as the device says it can");
    }

    if (renderer) {
        SDL_DestroyRenderer(renderer);
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("multi-mesh gpu");
}

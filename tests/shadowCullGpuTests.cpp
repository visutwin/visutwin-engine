// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// GPU instance culling of shadow casters, through the engine on this build's real device: a grid
// of GPU-culled instances, most of them outside each light's shadow frustum, lit by a directional,
// a spot and an omni light that cast shadows. Each shadow face that lists the instances gets an
// output of its own whose visible count is a CPU sphere test against the face's frustum, and
// every shadow map is the same bytes with the culling on and off. Label `gpu`.
// This executable carries the metal-cpp implementation unit.
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/light/lightComponent.h"
#include "framework/components/light/lightComponentSystem.h"
#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/instanceCuller.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/light.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"
#include "scene/renderer/shadowMap.h"
#include "scene/scene.h"
#include "support/check.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    constexpr int kSize = 128;
    constexpr int kGrid = 21;          // 21 x 21 boxes, 10 units apart over x and z in [-100, 100]
    constexpr float kRadius = 0.9f;    // a unit box's half diagonal, rounded up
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
    SDL_Window* window = SDL_CreateWindow("shadow-cull", 64, 64, flags);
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
            return finish("shadow cull");
        }

        auto engine = makeTestEngine<RenderComponentSystem, LightComponentSystem, CameraComponentSystem>(device);

        TextureOptions colourOptions;
        colourOptions.name = "shadow-cull-colour";
        colourOptions.width = kSize;
        colourOptions.height = kSize;
        colourOptions.format = PixelFormat::PIXELFORMAT_RGBA8;
        colourOptions.mipmaps = false;
        auto colour = std::make_shared<Texture>(device.get(), colourOptions);
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = colour.get();
        targetOptions.name = "shadow-cull-target";
        const auto target = device->createRenderTarget(targetOptions);

        // A camera 20 units up and back, looking down at the middle of the grid.
        auto* cameraEntity = addTo(engine->root(), newEntity(engine.get(), "camera"));
        cameraEntity->setLocalPosition(0.0f, 20.0f, 30.0f);
        cameraEntity->setLocalEulerAngles(-35.0f, 0.0f, 0.0f);
        auto* cameraComponent = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());
        cameraComponent->camera()->setRenderTarget(target);
        cameraComponent->camera()->setFarClip(200.0f);

        auto* sun = addTo(engine->root(), newEntity(engine.get(), "sun"));
        sun->setLocalEulerAngles(45.0f, 30.0f, 0.0f);
        auto* directional = static_cast<LightComponent*>(sun->addComponent<LightComponent>());
        directional->setType(LightType::LIGHTTYPE_DIRECTIONAL);
        directional->setCastShadows(true);
        directional->setShadowDistance(40.0f);
        directional->setShadowResolution(1024);

        auto* spotEntity = addTo(engine->root(), newEntity(engine.get(), "spot"));
        spotEntity->setLocalPosition(0.0f, 12.0f, 0.0f);
        auto* spot = static_cast<LightComponent*>(spotEntity->addComponent<LightComponent>());
        spot->setType(LightType::LIGHTTYPE_SPOT);
        spot->setOuterConeAngle(35.0f);
        spot->setInnerConeAngle(20.0f);
        spot->setRange(30.0f);
        spot->setCastShadows(true);

        auto* omniEntity = addTo(engine->root(), newEntity(engine.get(), "omni"));
        omniEntity->setLocalPosition(20.0f, 3.0f, 0.0f);
        auto* omni = static_cast<LightComponent*>(omniEntity->addComponent<LightComponent>());
        omni->setType(LightType::LIGHTTYPE_OMNI);
        omni->setRange(15.0f);
        omni->setCastShadows(true);

        // The instances: unit boxes on a 10-unit grid.
        auto material = std::make_shared<StandardMaterial>();
        const auto mesh = createMeshFromGeometry(device, createBoxGeometry());
        auto* holder = addTo(engine->root(), newEntity(engine.get(), "instances"));
        auto* render = static_cast<RenderComponent*>(holder->addComponent<RenderComponent>());
        auto* meshInstance = render->addMeshInstance(std::make_unique<MeshInstance>(mesh.get(), material.get(), holder));
        render->setCastShadows(true);
        constexpr int kCount = kGrid * kGrid;
        std::vector<Vector3> centres;
        VertexBufferOptions records;
        records.data.resize(kCount * 80);
        for (int i = 0; i < kCount; ++i) {
            float record[20] = {};
            record[0] = record[5] = record[10] = record[15] = 1.0f;
            record[12] = static_cast<float>(i % kGrid - kGrid / 2) * 10.0f;
            record[13] = 0.5f;
            record[14] = static_cast<float>(i / kGrid - kGrid / 2) * 10.0f;
            record[16] = record[17] = record[18] = record[19] = 1.0f;
            centres.emplace_back(record[12], record[13], record[14]);
            std::memcpy(records.data.data() + i * 80, record, sizeof(record));
        }
        meshInstance->setInstancing(device->createVertexBuffer(VertexFormat::colorInstancingFormat(), kCount, records),
            kCount);
        meshInstance->enableGpuInstanceCulling(device.get(), kRadius);

        engine->setDeferUnreadyDraws(false);
        engine->start();
        const auto frame = [&] {
            engine->update(1.0f / 60.0f);
            engine->render();
        };
        frame();
        frame();
        const int version = device->renderVersion();

        // Every face listing the instances this frame: its output's count against the CPU test.
        const std::vector<std::pair<const char*, LightComponent*>> lights = {
            {"directional", directional}, {"spot", spot}, {"omni", omni}};
        for (const auto& [name, component] : lights) {
            Light* light = component->light();
            int faces = 0;
            int matched = 0;
            int kept = 0;
            for (const auto& rd : light->renderDataList()) {
                if (!rd || rd->visibleCastersFrame != version || !rd->shadowCamera ||
                    std::find(rd->visibleCasters.begin(), rd->visibleCasters.end(), meshInstance) ==
                        rd->visibleCasters.end()) {
                    continue;
                }
                ++faces;
                Camera* shadowCamera = rd->shadowCamera.get();
                const Matrix4 vp = shadowCamera->projectionMatrix() * shadowCamera->node()->worldTransform().inverse();
                float planes[6][4];
                InstanceCuller::extractFrustumPlanes(reinterpret_cast<const float*>(&vp), planes);
                uint32_t expected = 0;
                for (const Vector3& c : centres) {
                    bool inside = true;
                    for (const auto& plane : planes) {
                        inside = inside && plane[0] * c.getX() + plane[1] * c.getY() + plane[2] * c.getZ() + plane[3] >=
                            -kRadius;
                    }
                    expected += inside ? 1u : 0u;
                }
                const auto* output = meshInstance->culledOutput(shadowCamera, version);
                const uint32_t visible = output ? output->culler->visibleCountReadback() : ~0u;
                matched += visible == expected ? 1 : 0;
                kept += static_cast<int>(visible);
                if (visible != expected) {
                    std::cout << "  " << name << " face " << rd->face << ": " << visible << " visible, expected "
                              << expected << '\n';
                }
            }
            check(faces > 0 && matched == faces, std::string("each ") + name + " face listing the instances (" +
                std::to_string(faces) + ") culls them to its frustum");
            check(kept > 0 && kept < kCount * faces, std::string("and the ") + name +
                " faces keep some and drop some: " + std::to_string(kept) + " of " + std::to_string(kCount * faces));
        }

        // The shadow maps with the culling on, then off: the same bytes.
        const auto maps = [&] {
            std::vector<std::vector<uint8_t>> bytes;
            for (const auto& [name, component] : lights) {
                std::vector<uint8_t> map;
                const ShadowMap* shadowMap = component->light()->shadowMap();
                if (!shadowMap || !shadowMap->shadowTexture() || !shadowMap->shadowTexture()->read(map)) {
                    map.clear();
                }
                bytes.push_back(std::move(map));
            }
            return bytes;
        };
        const auto culledMaps = maps();
        meshInstance->disableGpuInstanceCulling();
        frame();
        frame();
        const auto wholeMaps = maps();
        for (size_t i = 0; i < lights.size(); ++i) {
            check(!culledMaps[i].empty() && culledMaps[i] == wholeMaps[i],
                std::string("the ") + lights[i].first + " shadow map is the same with the casters culled (" +
                std::to_string(culledMaps[i].size()) + " bytes)");
        }

        engine->destroy();
    }

    if (renderer) {
        SDL_DestroyRenderer(renderer);
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("shadow cull");
}

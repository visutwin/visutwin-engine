// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// An original scene (upstream has no counterpart): 48 different meshes, 256 instances each,
// scattered over a field the camera skims. Drawn either as ONE MultiMesh (one mesh instance,
// one cull dispatch, one indirect multi-draw for every mesh) or as 48 instanced mesh instances
// (a cull dispatch and an indirect draw per mesh). GPU culling is on in both.
//
// Keys: 1 one MultiMesh, 2 a mesh instance per mesh, G GPU culling on / off, 3 pause.
// VISUTWIN_MULTI_MESH=0 starts with a mesh instance per mesh.
//
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <numbers>
#include <random>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/light/lightComponent.h"
#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"
#include "scene/multiMesh.h"

using namespace visutwin::canvas;

namespace
{
    constexpr int kMeshes = 48;
    constexpr int kInstancesPerMesh = 256;
    constexpr float kField = 120.0f;

    /// Mesh k: a rounded box, a sphere, a cone or a torus, each kind in twelve variations.
    PrimitiveGeometry variation(const int k)
    {
        const int v = k / 4;
        switch (k % 4) {
        case 0: {
            RoundedBoxGeometryOptions options;
            options.halfExtents[0] = 0.3f + 0.05f * static_cast<float>(v % 4);
            options.halfExtents[1] = 0.3f + 0.08f * static_cast<float>(v % 3);
            options.halfExtents[2] = 0.3f + 0.04f * static_cast<float>(v % 5);
            options.radius = 0.04f + 0.02f * static_cast<float>(v % 4);
            options.radiusSegments = 4;
            return createRoundedBoxGeometry(options);
        }
        case 1:
            return createSphereGeometry(0.4f + 0.02f * static_cast<float>(v), 8 + 2 * v, 12 + 2 * v);
        case 2:
            return createConeBaseGeometry(0.45f, 0.04f * static_cast<float>(v), 0.8f + 0.06f * static_cast<float>(v),
                1, 12 + v, v % 2 == 1);
        default:
            return createTorusGeometry(0.08f + 0.012f * static_cast<float>(v), 0.32f, 360.0f, 16 + 2 * v, 8 + v);
        }
    }
}

class MultiMeshExample final : public ExampleApp
{
public:
    MultiMeshExample() : ExampleApp({}) {}

protected:
    bool create() override
    {
        scene()->setSkyboxMip(2);
        scene()->setExposure(0.5f);
        _helipad = std::make_unique<Asset>("helipad-env-atlas", AssetType::TEXTURE,
            assetPath("cubemaps/helipad-env-atlas.png"),
            AssetData{.type = TextureType::TEXTURETYPE_RGBP, .mipmaps = false});
        if (Texture* atlas = _helipad->resourceAs<Texture>()) {
            scene()->setEnvAtlas(atlas);
        }

        _material = std::make_shared<StandardMaterial>();
        // White, as the instances' colour: Metal's instancing takes it, Vulkan's the material's.
        _material->setDiffuse(Color(1.0f, 1.0f, 1.0f, 1.0f));
        _material->setUseMetalness(true);
        _material->setMetalness(0.2f);
        _material->setGloss(0.55f);

        _ground = std::make_shared<StandardMaterial>();
        _ground->setDiffuse(Color(0.35f, 0.4f, 0.35f, 1.0f));
        Entity* ground = createPrimitive("plane", _ground.get(), Vector3(0.0f, 0.0f, 0.0f),
            Vector3(kField * 1.2f, 1.0f, kField * 1.2f));
        if (auto* render = ground->findComponent<RenderComponent>()) {
            render->setCastShadows(false);
        }

        Entity* light = createDirectionalLight(Vector3(-45.0f, 30.0f, 0.0f), Color(1.0f, 1.0f, 1.0f, 1.0f), 1.6f, true);
        if (auto* lightComponent = light->findComponent<LightComponent>()) {
            lightComponent->setShadowDistance(40.0f);
            lightComponent->setShadowResolution(2048);
            // About one shadow texel.
            lightComponent->setShadowNormalBias(0.05f);
        }

        buildScene();

        _camera = createCamera(Vector3(0.0f, 3.0f, 0.0f));
        if (auto* camera = _camera->findComponent<CameraComponent>()) {
            camera->camera()->setClearColor(Color(0.55f, 0.65f, 0.8f, 1.0f));
            camera->camera()->setFarClip(200.0f);
        }

        if (const char* value = std::getenv("VISUTWIN_MULTI_MESH"); value && value[0] == '0') {
            _multi = false;
        }
        applyMode();
        placeCamera();
        spdlog::info("Keys: 1 one MultiMesh, 2 a mesh instance per mesh, G GPU culling on / off, 3 pause");
        return true;
    }

    void update(const float dt) override
    {
        if (!_paused) {
            _time += dt;
            placeCamera();
        }
        const auto* keyboard = engine()->keyboard();
        if (!keyboard) {
            return;
        }
        if (keyboard->wasPressed(Key::Digit1) || keyboard->wasPressed(Key::Digit2)) {
            _multi = keyboard->wasPressed(Key::Digit1);
            applyMode();
        } else if (keyboard->wasPressed(Key::G)) {
            _culling = !_culling;
            applyCulling();
        } else if (keyboard->wasPressed(Key::Digit3)) {
            _paused = !_paused;
        }
    }

    void destroy() override
    {
        _multiMesh.reset();
    }

private:
    void buildScene()
    {
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        _multiMesh = std::make_shared<MultiMesh>(device().get());
        std::vector<std::vector<Matrix4>> transforms(kMeshes);
        for (int k = 0; k < kMeshes; ++k) {
            _meshes.push_back(createMeshFromGeometry(device(), variation(k)));
            const int member = _multiMesh->addMesh(_meshes.back());
            for (int i = 0; i < kInstancesPerMesh; ++i) {
                const float scale = 0.6f + 0.8f * unit(rng);
                const Vector3 position((unit(rng) - 0.5f) * kField, 0.5f * scale, (unit(rng) - 0.5f) * kField);
                const Quaternion rotation = Quaternion::fromEulerAngles(0.0f, unit(rng) * 360.0f, 0.0f);
                const Matrix4 transform = Matrix4::trs(position, rotation, Vector3(scale, scale, scale));
                _multiMesh->addInstance(member, transform);
                transforms[static_cast<size_t>(k)].push_back(transform);
            }
        }
        _multiMesh->build();

        _multiEntity = new Entity();
        _multiEntity->setName("MultiMesh");
        _multiEntity->setEngine(engine());
        auto* multiRender = static_cast<RenderComponent*>(_multiEntity->addComponent<RenderComponent>());
        auto multiInstance = std::make_unique<MeshInstance>(_multiMesh->mesh().get(), _material.get(), _multiEntity);
        multiInstance->setMultiMesh(_multiMesh);
        _multiInstances.push_back(multiInstance.get());
        multiRender->addMeshInstance(std::move(multiInstance));
        root()->addChild(_multiEntity);

        // The same instances, a mesh instance per mesh.
        _separateEntity = new Entity();
        _separateEntity->setName("PerMesh");
        _separateEntity->setEngine(engine());
        auto* separateRender = static_cast<RenderComponent*>(_separateEntity->addComponent<RenderComponent>());
        for (int k = 0; k < kMeshes; ++k) {
            const auto& list = transforms[static_cast<size_t>(k)];
            constexpr size_t kRecord = VertexFormat::INSTANCING_MATRIX_COLOR_SIZE;
            VertexBufferOptions options;
            options.data.resize(list.size() * kRecord);
            const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
            for (size_t i = 0; i < list.size(); ++i) {
                std::memcpy(options.data.data() + i * kRecord, &list[i], sizeof(Matrix4));
                std::memcpy(options.data.data() + i * kRecord + sizeof(Matrix4), white, sizeof(white));
            }
            auto buffer = device()->createVertexBuffer(VertexFormat::colorInstancingFormat(),
                static_cast<int>(list.size()), options);
            auto instance = std::make_unique<MeshInstance>(_meshes[static_cast<size_t>(k)].get(), _material.get(),
                _separateEntity);
            instance->setInstancing(buffer, static_cast<int>(list.size()));
            _separateInstances.push_back(instance.get());
            _radii.push_back(_multiMesh->memberRadius(k));
            separateRender->addMeshInstance(std::move(instance));
        }
        root()->addChild(_separateEntity);
        applyCulling();
    }

    void applyCulling()
    {
        const auto set = [&](MeshInstance* instance, const float radius) {
            if (_culling) {
                instance->enableGpuInstanceCulling(device().get(), radius);
            } else {
                instance->disableGpuInstanceCulling();
            }
        };
        for (MeshInstance* instance : _multiInstances) {
            set(instance, 0.0f);
        }
        for (size_t k = 0; k < _separateInstances.size(); ++k) {
            set(_separateInstances[k], _radii[k]);
        }
        spdlog::info("GPU culling {}", _culling ? "on" : "off");
    }

    void applyMode()
    {
        _multiEntity->setEnabled(_multi);
        _separateEntity->setEnabled(!_multi);
        spdlog::info("{}", _multi ? "One MultiMesh: one draw call for every mesh"
                                  : "A mesh instance per mesh: one draw call each");
    }

    void placeCamera()
    {
        const float angle = _time * 0.1f;
        const float radius = kField * 0.35f;
        const Vector3 position(radius * std::sin(angle), 3.0f, radius * std::cos(angle));
        _camera->setPosition(position.getX(), position.getY(), position.getZ());
        _camera->lookAt(Vector3(radius * std::sin(angle + 1.2f), 1.0f, radius * std::cos(angle + 1.2f)));
    }

    std::unique_ptr<Asset> _helipad;
    std::shared_ptr<StandardMaterial> _material;
    std::shared_ptr<StandardMaterial> _ground;
    std::vector<std::shared_ptr<Mesh>> _meshes;
    std::shared_ptr<MultiMesh> _multiMesh;
    std::vector<MeshInstance*> _multiInstances;
    std::vector<MeshInstance*> _separateInstances;
    std::vector<float> _radii;
    Entity* _multiEntity = nullptr;
    Entity* _separateEntity = nullptr;
    Entity* _camera = nullptr;
    bool _multi = true;
    bool _culling = true;
    bool _paused = false;
    float _time = 0.0f;
};

VISUTWIN_EXAMPLE_MAIN(MultiMeshExample)

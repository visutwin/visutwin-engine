// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream graphics/instancing-custom.
//
// 3000 instanced spheres pulled toward a large sphere bobbing through the cloud.
//
// DEVIATION: a material here has no custom per-instance attributes or named parameters, so the
// formula upstream's instancing chunk evaluates runs on the CPU, writing matrices into one
// dynamic instance buffer per frame in flight, which also keeps the instancing bounds current.
// DEVIATION: a fixed-seed std::mt19937 places the instances, so every run is the same.
//
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/constants.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"

using namespace visutwin::canvas;

namespace
{
    constexpr int kInstanceCount = 3000;

    struct InstanceData
    {
        Vector3 position;
        float scale = 1.0f;
    };
}

class InstancingCustomExample final: public ExampleApp
{
public:
    InstancingCustomExample(): ExampleApp({}) {}

protected:
    bool create() override
    {
        _envAtlas = std::make_unique<Asset>("helipad-env-atlas", AssetType::TEXTURE,
            assetPath("cubemaps/table-mountain-env-atlas.png"),
            AssetData{.type = TextureType::TEXTURETYPE_RGBP, .mipmaps = false});
        Texture* envAtlas = _envAtlas->resourceAs<Texture>();
        if (!envAtlas) {
            spdlog::error("Failed to load cubemaps/table-mountain-env-atlas.png");
            return false;
        }

        scene()->setSkyboxMip(2);
        scene()->setExposure(0.8f);
        scene()->setEnvAtlas(envAtlas);

        scene()->setAmbientLight(0.1f, 0.1f, 0.1f);

        _camera = createCamera(Vector3(0.0f, 0.0f, 0.0f));
        if (auto* component = _camera->findComponent<CameraComponent>()) {
            component->setToneMapping(TONEMAP_ACES);
        }

        constexpr float range = 10.0f;
        std::mt19937 rng(2026u);
        std::uniform_real_distribution<float> random(0.0f, 1.0f);
        _instances.resize(kInstanceCount);
        for (InstanceData& instance : _instances) {
            const float x = random(rng) * range - range * 0.5f;
            const float y = random(rng) * range - range * 0.5f;
            const float z = random(rng) * range - range * 0.5f;
            instance.position = Vector3(x, y, z);
            instance.scale = 0.1f + random(rng) * 0.1f;
        }

        _matrices.resize(static_cast<size_t>(kInstanceCount) * 16);
        const int bufferCount = std::max(1, device()->maxFramesInFlight());
        for (int i = 0; i < bufferCount; ++i) {
            VertexBufferOptions options;
            options.usage = BUFFER_DYNAMIC;
            options.data.resize(_matrices.size() * sizeof(float));
            _instanceBuffers.push_back(device()->createVertexBuffer(VertexFormat::defaultInstancingFormat(),
                kInstanceCount, options));
        }

        _material = std::make_shared<StandardMaterial>();
        _material->setGloss(0.5f);
        _material->setMetalness(1.0f);
        _material->setDiffuse(Color(0.7f, 0.5f, 0.7f, 1.0f));
        _material->setUseMetalness(true);

        Entity* instancingEntity = createPrimitive("sphere", _material.get());
        instancingEntity->setName("InstancingEntity");
        if (auto* render = instancingEntity->findComponent<RenderComponent>(); render && !render->meshInstances().empty()) {
            _instancedMesh = render->meshInstances()[0];
        }

        _sphere = createPrimitive("sphere", _material.get(), Vector3(0.0f, 0.0f, 0.0f), Vector3(2.0f, 2.0f, 2.0f));
        _sphere->setName("sphere");

        updateInstances(Vector3(0.0f, 0.0f, 0.0f));
        return true;
    }

    void update(const float dt) override
    {
        _time += dt;

        const Vector3 spherePosition(0.0f, std::sin(_time) * 2.0f, 0.0f);
        _sphere->setLocalPosition(spherePosition);

        updateInstances(spherePosition);

        _camera->setLocalPosition(8.0f * std::sin(_time * 0.1f), 0.0f, 8.0f * std::cos(_time * 0.1f));
        _camera->lookAt(Vector3(0.0f, 0.0f, 0.0f));
    }

private:
// Each position pulled toward `center` by exp(-0.2 d) of the distance d, with its own scale.
    void updateInstances(const Vector3& center)
    {
        if (!_instancedMesh) {
            return;
        }
        for (size_t i = 0; i < _instances.size(); ++i) {
            const InstanceData& instance = _instances[i];
            const Vector3 direction = instance.position - center;
            const float displacement = std::exp(-direction.length() * 0.2f);
            const Vector3 worldPosition = instance.position - direction * displacement;
            const Matrix4 matrix = Matrix4::trs(worldPosition, Quaternion(0.0f, 0.0f, 0.0f, 1.0f),
                Vector3(instance.scale, instance.scale, instance.scale));
            matrix.store(&_matrices[i * 16]);
        }

        _bufferIndex = (_bufferIndex + 1) % _instanceBuffers.size();
        const auto& buffer = _instanceBuffers[_bufferIndex];
        buffer->writeRange(0, _matrices.data(), _matrices.size() * sizeof(float));
        _instancedMesh->setInstancing(buffer, kInstanceCount);
    }

    std::unique_ptr<Asset> _envAtlas;
    std::shared_ptr<StandardMaterial> _material;
    std::vector<InstanceData> _instances;
    std::vector<float> _matrices;
    std::vector<std::shared_ptr<VertexBuffer>> _instanceBuffers;
    size_t _bufferIndex = 0;
    MeshInstance* _instancedMesh = nullptr;
    Entity* _sphere = nullptr;
    Entity* _camera = nullptr;
    float _time = 0.0f;
};

VISUTWIN_EXAMPLE_MAIN(InstancingCustomExample)

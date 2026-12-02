// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Port of upstream's graphics/instancing-basic: 1000 cylinders drawn in one call from
// per-instance matrices with a StandardMaterial.
//
// DEVIATION: a fixed RNG seed, so the layout is reproducible.
//
#include <cmath>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/constants.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

constexpr int instanceCount = 1000;

class InstancingBasicExample final: public ExampleApp
{
public:
    InstancingBasicExample(): ExampleApp({}) {}

protected:
    bool create() override
    {
        spdlog::info("*** Instancing-Basic Example ***");

        scene()->setSkyboxMip(2);
        scene()->setExposure(0.3f);
        scene()->setAmbientLight(0.1f, 0.1f, 0.1f);

        _helipad = std::make_unique<Asset>(
            "helipad-env-atlas",
            AssetType::TEXTURE,
            assetPath("cubemaps/helipad-env-atlas.png"),
            AssetData{
                .type = TextureType::TEXTURETYPE_RGBP,
                .mipmaps = false
            }
        );
        Texture* helipadTexture = _helipad->resourceAs<Texture>();
        if (!helipadTexture) {
            spdlog::error("Failed to load helipad texture");
            return false;
        }
        scene()->setEnvAtlas(helipadTexture);

        _camera = createCamera(Vector3(0.0f, 0.0f, 10.0f));
        if (auto* cameraComp = _camera->findComponent<CameraComponent>()) {
            cameraComp->setToneMapping(TONEMAP_ACES);
        }

// Instancing needs nothing from the material: the variant follows the per-instance buffer.
        _material = std::make_shared<StandardMaterial>();
        _material->setGloss(0.6f);
        _material->setMetalness(0.7f);
        _material->setUseMetalness(true);

        auto* cylinder = createPrimitive("cylinder", _material.get());
        cylinder->setName("InstancingEntity");
        auto* renderComp = cylinder->findComponent<RenderComponent>();

// One column-major float4x4 per instance; the base colour comes from the material.
        constexpr int kInstanceDataBytes = VertexFormat::INSTANCING_MATRIX_SIZE;

        std::vector<uint8_t> instanceBytes(static_cast<size_t>(instanceCount) * kInstanceDataBytes);

        std::mt19937 rng(42);  // fixed seed for deterministic layout
        std::uniform_real_distribution<float> dist01(0.0f, 1.0f);

        constexpr float radius = 5.0f;

        for (int i = 0; i < instanceCount; ++i) {
            const float px = dist01(rng) * radius - radius * 0.5f;
            const float py = dist01(rng) * radius - radius * 0.5f;
            const float pz = dist01(rng) * radius - radius * 0.5f;

            const float sx = 0.1f + dist01(rng) * 0.1f;
            const float sy = 0.1f + dist01(rng) * 0.3f;
            const float sz = 0.1f + dist01(rng) * 0.1f;

            const auto rot = Quaternion::fromEulerAngles(
                static_cast<float>(i) * 30.0f,
                static_cast<float>(i) * 50.0f,
                static_cast<float>(i) * 70.0f
            );

            const auto pos = Vector3(px, py, pz);
            const auto scl = Vector3(sx, sy, sz);

            const auto matrix = Matrix4::trs(pos, rot, scl);

            auto* dst = instanceBytes.data() + static_cast<size_t>(i) * kInstanceDataBytes;
            std::memcpy(dst, &matrix, kInstanceDataBytes);
        }

        auto instanceFormat = VertexFormat::defaultInstancingFormat();
        VertexBufferOptions vbOptions;
        vbOptions.data = std::move(instanceBytes);
        auto instanceBuffer = device()->createVertexBuffer(instanceFormat, instanceCount, vbOptions);

        if (renderComp && !renderComp->meshInstances().empty()) {
            auto* cylinderMeshInst = renderComp->meshInstances()[0];
            if (cylinderMeshInst) {
                cylinderMeshInst->setInstancing(instanceBuffer, instanceCount);
                spdlog::info("Instancing enabled: {} instances", instanceCount);
            }
        } else {
            spdlog::warn("No mesh instances found on cylinder render component");
        }

        spdlog::info("Instancing-Basic: {} cylinders in one draw call. ESC to exit.", instanceCount);
        return true;
    }

    void update(const float dt) override
    {
        _angle += dt * 0.2f;
        _camera->setLocalPosition(
            8.0f * std::sin(_angle),
            0.0f,
            8.0f * std::cos(_angle)
        );

        _camera->lookAt(Vector3(0.0f, 0.0f, 0.0f));
    }

    void destroy() override
    {
        spdlog::info("*** Instancing-Basic Example Finished ***");
    }

private:
    std::unique_ptr<Asset> _helipad;
    std::shared_ptr<StandardMaterial> _material;
    Entity* _camera = nullptr;
    float _angle = 0.0f;
};

VISUTWIN_EXAMPLE_MAIN(InstancingBasicExample)

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 31.10.2026
//
// Port of upstream graphics/instancing-gooch.
//
// Gooch shading on instanced trees, a skinned and morphed dancing character and static ground.
//
// DEVIATIONS:
// - The Gooch material is a StandardMaterial overriding forwardUserLitColor
//   (forward-fragment-user), not a ShaderMaterial, so the engine's vertex stages bring instancing,
//   skinning and morphing; the brightness is per fragment, upstream's per vertex.
// - The light direction is scene-wide data (Scene::setUserShaderData, slot 0).
// - An instance is a matrix; the trees are placed by a fixed-seed generator.
// - The ground colour is gamma-encoded first: material colours are decoded here, and upstream's
//   shader uses its colour as linear.
//
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <random>
#include <vector>

#include "animClips.h"
#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "framework/components/anim/animComponent.h"
#include "framework/components/anim/animComponentSystem.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/render/renderComponent.h"
#include "framework/parsers/glbContainerResource.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"

using namespace visutwin::canvas;

namespace
{
    constexpr int kInstanceCount = 500;

// Replaces the lit colour; fog, tone mapping and gamma after it are the forward program's.
    constexpr const char* kGoochChunk = R"slang(
float3 forwardUserLitColor(float3 color, float3 albedo, float3 worldNormal, float3 worldPos)
{
    // Gooch shading constants
    const float diffuseCool = 0.4;
    const float diffuseWarm = 0.4;
    const float3 cool = float3(0.0, 0.0, 0.6);
    const float3 warm = float3(0.6, 0.0, 0.0);

    // wrap-around diffuse lighting, toward the light direction in the scene's user data
    const float brightness = (dot(normalize(worldNormal), lighting.userData[0].xyz) + 1.0) * 0.5;

    // simple Gooch shading that highlights structural and contextual data
    const float3 kCool = min(cool + diffuseCool * albedo, float3(1.0));
    const float3 kWarm = min(warm + diffuseWarm * albedo, float3(1.0));
    return lerp(kCool, kWarm, brightness);
}

float forwardUserFogFactor(float fogFactor, float3 worldPos)
{
    return fogFactor;
}

float3 forwardUserFragmentEnd(float3 color, float3 worldPos, float3 worldNormal)
{
    return color;
}
)slang";

    std::shared_ptr<StandardMaterial> createGoochMaterial(Texture* texture, const Color& linear = Color(1, 1, 1, 1))
    {
        auto material = std::make_shared<StandardMaterial>();
        material->setDiffuse(Color(linearToGamma(linear.r), linearToGamma(linear.g),
            linearToGamma(linear.b), 1.0f));
        if (texture) {
            material->setDiffuseMap(texture);
        }
        material->setShaderChunk("forward-fragment-user", kGoochChunk);
        return material;
    }
}

class InstancingGoochExample final : public ExampleApp
{
public:
    InstancingGoochExample() : ExampleApp({}) {}

protected:
    void configure(AppOptions& options) override
    {
        options.registerComponentSystem<AnimComponentSystem>();
    }

    bool create() override
    {
        _treeAsset = std::make_unique<Asset>("tree", AssetType::CONTAINER, assetPath("models/low-poly-tree.glb"));
        _bitmojiAsset = std::make_unique<Asset>("model", AssetType::CONTAINER, assetPath("models/bitmoji.glb"));
        _danceAsset = std::make_unique<Asset>("danceAnim", AssetType::CONTAINER,
            assetPath("animations/bitmoji/win-dance.glb"));
        _helipadAsset = std::make_unique<Asset>("helipad-env-atlas", AssetType::TEXTURE,
            assetPath("cubemaps/helipad-env-atlas.png"),
            AssetData{.type = TextureType::TEXTURETYPE_RGBP, .mipmaps = false});
        auto* tree = _treeAsset->resourceAs<ContainerResource>();
        auto* bitmoji = _bitmojiAsset->resourceAs<ContainerResource>();
        Texture* helipad = _helipadAsset->resourceAs<Texture>();
        const auto danceTrack = firstAnimTrack(_danceAsset.get());
        if (!tree || !bitmoji || !helipad || !danceTrack) {
            spdlog::error("instancing-gooch needs the low-poly tree, bitmoji, its win-dance clip and the helipad atlas");
            return false;
        }

        scene()->setSkyboxMip(2);
        scene()->setEnvAtlas(helipad);

        _camera = createCamera(Vector3(0.0f, 3.0f, 8.0f));
        _camera->findComponent<CameraComponent>()->setToneMapping(TONEMAP_ACES);

        std::mt19937 random(7u);
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        constexpr float radius0 = 2.0f;
        constexpr float radius1 = 10.0f;
        constexpr int kInstanceBytes = VertexFormat::INSTANCING_MATRIX_SIZE;
        std::vector<uint8_t> instanceBytes(static_cast<size_t>(kInstanceCount) * kInstanceBytes);
        for (int i = 0; i < kInstanceCount; ++i) {
            const float angle = unit(random) * 2.0f * std::numbers::pi_v<float>;
            const float radius = std::sqrt(unit(random) * (radius1 * radius1 - radius0 * radius0) + radius0 * radius0);
            const float scale = 0.03f + unit(random) * 0.25f;
            const Matrix4 matrix = Matrix4::trs(Vector3(radius * std::cos(angle), 1.0f, radius * std::sin(angle)),
                Quaternion::fromEulerAngles(0.0f, 0.0f, 0.0f), Vector3(scale, scale, scale));
            std::memcpy(instanceBytes.data() + static_cast<size_t>(i) * kInstanceBytes, &matrix, kInstanceBytes);
        }
        VertexBufferOptions options;
        options.data = std::move(instanceBytes);
        _instances = device()->createVertexBuffer(VertexFormat::defaultInstancingFormat(), kInstanceCount, options);

        Entity* forest = tree->instantiateRenderEntity();
        forest->setEngine(engine());
        root()->addChild(forest);
        MeshInstance* treeInstance = nullptr;
        for (auto* render : forest->findComponents<RenderComponent>()) {
            if (!render->meshInstances().empty()) {
                treeInstance = render->meshInstances()[0];
                break;
            }
        }
        if (!treeInstance) {
            spdlog::error("instancing-gooch: the tree has no mesh instance");
            return false;
        }
        const auto* treeMaterial = dynamic_cast<const StandardMaterial*>(treeInstance->material());
        auto material = createGoochMaterial(treeMaterial ? treeMaterial->diffuseMap() : nullptr);
        treeInstance->setMaterial(material);
        treeInstance->setInstancing(_instances, kInstanceCount);

        _groundMaterial = createGoochMaterial(nullptr, Color(0.13f, 0.55f, 0.13f, 1.0f));
        createPrimitive("box", _groundMaterial.get(), Vector3(0.0f, -0.5f, 0.0f), Vector3(30.0f, 1.0f, 30.0f))
            ->setName("Ground");

        Entity* bitmojiEntity = bitmoji->instantiateRenderEntity();
        bitmojiEntity->setEngine(engine());
        bitmojiEntity->setLocalScale(2.5f, 2.5f, 2.5f);
        root()->addChild(bitmojiEntity);
        for (auto* render : bitmojiEntity->findComponents<RenderComponent>()) {
            for (auto* meshInstance : render->meshInstances()) {
                meshInstance->setCastShadows(false);
                const auto* source = dynamic_cast<const StandardMaterial*>(meshInstance->material());
                meshInstance->setMaterial(createGoochMaterial(source ? source->diffuseMap() : nullptr));
            }
        }

        auto* anim = static_cast<AnimComponent*>(bitmojiEntity->addComponent<AnimComponent>());
        anim->assignAnimation("Walk", danceTrack, {}, 0.62f);
        return true;
    }

    void update(const float dt) override
    {
        _time += dt;

        const Vector3 lightDir = Vector3(std::sin(_time), -0.5f, std::cos(_time)).normalized();
        scene()->setUserShaderData(0, Vector4(-lightDir.getX(), -lightDir.getY(), -lightDir.getZ(), 0.0f));

        _camera->setLocalPosition(8.0f * std::sin(_time * 0.01f), 3.0f, 8.0f * std::cos(_time * 0.01f));
        _camera->lookAt(Vector3(0.0f, 1.0f, 0.0f));
    }

private:
    std::unique_ptr<Asset> _treeAsset;
    std::unique_ptr<Asset> _bitmojiAsset;
    std::unique_ptr<Asset> _danceAsset;
    std::unique_ptr<Asset> _helipadAsset;
    std::shared_ptr<VertexBuffer> _instances;
    std::shared_ptr<StandardMaterial> _groundMaterial;
    Entity* _camera = nullptr;
    float _time = 0.0f;
};

VISUTWIN_EXAMPLE_MAIN(InstancingGoochExample)

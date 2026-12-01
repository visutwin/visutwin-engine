// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// An original scene: upstream's decals are meshes (mesh-decals), with no projected decals in its
// cluster grid, so there is no example to port. It shows DecalComponent: images projected onto
// whatever surfaces lie inside each decal's box, applied to their base colour and normal before
// they are lit, so the decals take the lights, the shadows and the reflections of the surface.
//
// A grey floor, a brick wall (colour and normal maps) behind it, a sphere, a box and a capsule
// on the floor, lit by the helipad environment, a shadow-casting directional light of 1.5 (shadow
// distance 16, 2048 texels) and a
// warm omni light of 3 circling the objects through the cluster grid. The decals, all made here
// on the CPU (their images, and the scorch's normal map):
//   - a paint splat 3 units across, projected straight down, sweeping along x over the sphere and
//     the box and back every 12 seconds: it wraps over their tops and fades down their sides
//     (angle fade 0.3), and is cut off where they leave its box (edge fade 0.1);
//   - three overlapping floor splats in red, green and blue at priorities 0, 1 and 2 (the higher
//     on top);
//   - two scorch marks on the wall, each with a crater normal map that bends the bricks' own
//     shading, and one on the floor;
//   - a heart (textures/heart.png) projected from the front onto the sphere, turning slowly about
//     its projection axis.
//
// Keys:
//   1  decals on / off
//   2  the sphere's material receives decals / not (StandardMaterial::setReceiveDecals)
//   3  pause / resume the animation
//
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/decal/decalComponent.h"
#include "framework/components/decal/decalComponentSystem.h"
#include "framework/components/light/lightComponent.h"
#include "core/math/quaternion.h"
#include "platform/graphics/texture.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

namespace
{
    constexpr int kImageSize = 256;
    constexpr float kSweepPeriod = 12.0f;
    constexpr float kOrbitPeriod = 9.0f;

    float smoothstep(const float edge0, const float edge1, const float x)
    {
        const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    // A small deterministic generator, so the images are the same every run.
    struct Random
    {
        uint32_t state;
        float next()
        {
            state = state * 1664525u + 1013904223u;
            return static_cast<float>(state >> 8) / 16777216.0f;
        }
    };

    std::shared_ptr<Texture> makeTexture(GraphicsDevice* device, const char* name, const std::vector<uint8_t>& pixels,
        const bool srgb)
    {
        TextureOptions options;
        options.name = name;
        options.width = kImageSize;
        options.height = kImageSize;
        options.format = PixelFormat::PIXELFORMAT_RGBA8;
        options.mipmaps = true;
        options.srgb = srgb;
        options.minFilter = FilterMode::FILTER_LINEAR_MIPMAP_LINEAR;
        options.magFilter = FilterMode::FILTER_LINEAR;
        auto texture = std::make_shared<Texture>(device, options);
        // Clamped: a decal's image must not wrap in from the opposite edge.
        texture->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        texture->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        texture->setLevelData(0, pixels.data(), pixels.size());
        texture->upload();
        return texture;
    }

    // A white paint splat: a blob with droplets around it, the coverage in alpha (a decal
    // tints it with its colour).
    std::vector<uint8_t> splatImage(const uint32_t seed)
    {
        struct Circle
        {
            float x, y, r;
        };
        Random random{seed};
        std::vector<Circle> circles = {{0.0f, 0.0f, 0.24f}};
        for (int i = 0; i < 7; ++i) {
            const float angle = random.next() * 2.0f * std::numbers::pi_v<float>;
            const float distance = 0.1f + random.next() * 0.12f;
            circles.push_back({std::cos(angle) * distance, std::sin(angle) * distance, 0.1f + random.next() * 0.08f});
        }
        for (int i = 0; i < 16; ++i) {
            const float angle = random.next() * 2.0f * std::numbers::pi_v<float>;
            const float distance = 0.28f + random.next() * 0.17f;
            circles.push_back({std::cos(angle) * distance, std::sin(angle) * distance, 0.012f + random.next() * 0.035f});
        }
        std::vector<uint8_t> pixels(static_cast<size_t>(kImageSize * kImageSize * 4));
        for (int row = 0; row < kImageSize; ++row) {
            for (int column = 0; column < kImageSize; ++column) {
                const float x = (static_cast<float>(column) + 0.5f) / kImageSize - 0.5f;
                const float y = (static_cast<float>(row) + 0.5f) / kImageSize - 0.5f;
                float coverage = 0.0f;
                for (const Circle& circle : circles) {
                    const float d = std::hypot(x - circle.x, y - circle.y);
                    coverage = std::max(coverage, smoothstep(circle.r, circle.r - 0.006f, d));
                }
                uint8_t* p = &pixels[static_cast<size_t>((row * kImageSize + column) * 4)];
                p[0] = p[1] = p[2] = 255;
                p[3] = static_cast<uint8_t>(std::lround(coverage * 255.0f));
            }
        }
        return pixels;
    }

    // A scorch mark: soot fading out from the centre, and the crater's normal map, a bowl with a
    // raised rim, in tangent space with +y toward the image's top row.
    void scorchImages(std::vector<uint8_t>& color, std::vector<uint8_t>& normal)
    {
        color.assign(static_cast<size_t>(kImageSize * kImageSize * 4), 0);
        normal.assign(static_cast<size_t>(kImageSize * kImageSize * 4), 0);
        const auto height = [](const float x, const float y) {
            const float r = std::hypot(x, y);
            return -std::exp(-(r / 0.13f) * (r / 0.13f)) + 0.35f * std::exp(-((r - 0.17f) / 0.05f) * ((r - 0.17f) / 0.05f));
        };
        Random random{7u};
        std::vector<float> noise(static_cast<size_t>(kImageSize * kImageSize));
        for (float& n : noise) {
            n = random.next();
        }
        const float texel = 1.0f / kImageSize;
        const float relief = 0.08f;   // the crater's depth, in image widths
        for (int row = 0; row < kImageSize; ++row) {
            for (int column = 0; column < kImageSize; ++column) {
                const float x = (static_cast<float>(column) + 0.5f) * texel - 0.5f;
                const float y = (static_cast<float>(row) + 0.5f) * texel - 0.5f;   // down the image
                const float r = std::hypot(x, y);
                const float grain = noise[static_cast<size_t>(row * kImageSize + column)];
                const float soot = smoothstep(0.46f, 0.1f, r) * (0.8f + 0.2f * grain);
                uint8_t* c = &color[static_cast<size_t>((row * kImageSize + column) * 4)];
                const float burn = smoothstep(0.3f, 0.0f, r);
                c[0] = static_cast<uint8_t>(std::lround((0.09f + 0.06f * (1.0f - burn)) * 255.0f));
                c[1] = static_cast<uint8_t>(std::lround((0.06f + 0.04f * (1.0f - burn)) * 255.0f));
                c[2] = static_cast<uint8_t>(std::lround(0.05f * 255.0f));
                c[3] = static_cast<uint8_t>(std::lround(soot * 255.0f));

                // The slopes along the image's x and its UP (the negative row direction).
                const float dhdx = relief * (height(x + texel, y) - height(x - texel, y)) / (2.0f * texel);
                const float dhdUp = -relief * (height(x, y + texel) - height(x, y - texel)) / (2.0f * texel);
                float nx = -dhdx;
                float ny = -dhdUp;
                float nz = 1.0f;
                const float length = std::sqrt(nx * nx + ny * ny + nz * nz);
                nx /= length;
                ny /= length;
                nz /= length;
                uint8_t* n = &normal[static_cast<size_t>((row * kImageSize + column) * 4)];
                n[0] = static_cast<uint8_t>(std::lround((nx * 0.5f + 0.5f) * 255.0f));
                n[1] = static_cast<uint8_t>(std::lround((ny * 0.5f + 0.5f) * 255.0f));
                n[2] = static_cast<uint8_t>(std::lround((nz * 0.5f + 0.5f) * 255.0f));
                n[3] = 255;
            }
        }
    }
}

class ClusteredDecalsExample final : public ExampleApp
{
public:
    ClusteredDecalsExample() : ExampleApp({}) {}

protected:
    void configure(AppOptions& options) override
    {
        options.registerComponentSystem<DecalComponentSystem>();
    }

    bool create() override
    {
        const auto load = [](const char* name, const char* path, const bool srgb) {
            return std::make_unique<Asset>(name, AssetType::TEXTURE, assetPath(path), AssetData{.srgb = srgb});
        };
        _helipad = std::make_unique<Asset>("helipad-env-atlas", AssetType::TEXTURE,
            assetPath("cubemaps/helipad-env-atlas.png"),
            AssetData{.type = TextureType::TEXTURETYPE_RGBP, .mipmaps = false});
        _bricksColor = load("bricks-color", "textures/bricks076a/color.png", true);
        _bricksNormal = load("bricks-normal", "textures/bricks076a/normal.png", false);
        _heart = load("heart", "textures/heart.png", true);
        Texture* helipad = _helipad->resourceAs<Texture>();
        Texture* bricksColor = _bricksColor->resourceAs<Texture>();
        Texture* bricksNormal = _bricksNormal->resourceAs<Texture>();
        Texture* heart = _heart->resourceAs<Texture>();
        if (!helipad || !bricksColor || !bricksNormal || !heart) {
            spdlog::error("Failed to load the helipad atlas, the bricks or textures/heart.png");
            return false;
        }
        heart->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        heart->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        scene()->setEnvAtlas(helipad);
        scene()->setSkyboxMip(1);
        scene()->setSkyboxIntensity(0.5f);

        GraphicsDevice* graphics = device().get();
        _splat[0] = makeTexture(graphics, "splat-0", splatImage(11u), true);
        _splat[1] = makeTexture(graphics, "splat-1", splatImage(23u), true);
        _splat[2] = makeTexture(graphics, "splat-2", splatImage(37u), true);
        std::vector<uint8_t> scorchColor;
        std::vector<uint8_t> scorchNormal;
        scorchImages(scorchColor, scorchNormal);
        _scorch = makeTexture(graphics, "scorch", scorchColor, true);
        _crater = makeTexture(graphics, "crater", scorchNormal, false);

        // ------ The scene ------
        const auto material = [](const Color& color, const float gloss) {
            auto m = std::make_shared<StandardMaterial>();
            m->setDiffuse(color);
            m->setUseMetalness(true);
            m->setMetalness(0.0f);
            m->setGloss(gloss);
            return m;
        };
        _floorMaterial = material(Color(0.6f, 0.6f, 0.6f, 1.0f), 0.35f);
        _sphereMaterial = material(Color(0.85f, 0.85f, 0.85f, 1.0f), 0.7f);
        _boxMaterial = material(Color(0.35f, 0.45f, 0.6f, 1.0f), 0.5f);
        _capsuleMaterial = material(Color(0.7f, 0.6f, 0.45f, 1.0f), 0.5f);
        _wallMaterial = material(Color(1.0f, 1.0f, 1.0f, 1.0f), 0.3f);
        _wallMaterial->setDiffuseMap(bricksColor);
        _wallMaterial->setNormalMap(bricksNormal);
        _wallMaterial->setDiffuseMapTiling(Vector2(3.0f, 1.25f));
        _wallMaterial->setNormalMapTiling(Vector2(3.0f, 1.25f));

        createPrimitive("plane", _floorMaterial.get(), Vector3(0.0f, 0.0f, 0.0f), Vector3(12.0f, 1.0f, 12.0f))
            ->setName("Floor");
        createPrimitive("box", _wallMaterial.get(), Vector3(0.0f, 2.5f, -4.2f), Vector3(12.0f, 5.0f, 0.4f))
            ->setName("Wall");
        createPrimitive("sphere", _sphereMaterial.get(), Vector3(-1.8f, 1.0f, 0.0f), Vector3(2.0f, 2.0f, 2.0f))
            ->setName("Sphere");
        createPrimitive("box", _boxMaterial.get(), Vector3(1.6f, 0.75f, 0.3f), Vector3(1.5f, 1.5f, 1.5f))
            ->setName("Box");
        Entity* capsule = createPrimitive("capsule", _capsuleMaterial.get(), Vector3(0.2f, 0.4f, 2.2f),
            Vector3(0.8f, 0.8f, 0.8f));
        capsule->setName("Capsule");
        capsule->setLocalEulerAngles(0.0f, 30.0f, 90.0f);

        Entity* sun = createDirectionalLight(Vector3(50.0f, 30.0f, 0.0f), Color(1.0f, 0.97f, 0.92f, 1.0f), 1.5f, true);
        if (auto* light = sun->findComponent<LightComponent>()) {
            light->setShadowDistance(16.0f);
            light->setShadowResolution(2048);
            light->setShadowNormalBias(0.02f);
        }
        _omniEntity = new Entity();
        _omniEntity->setEngine(engine());
        _omniEntity->setName("Omni");
        auto* omni = static_cast<LightComponent*>(_omniEntity->addComponent<LightComponent>());
        omni->setType(LightType::LIGHTTYPE_OMNI);
        omni->setColor(Color(1.0f, 0.7f, 0.4f, 1.0f));
        omni->setIntensity(3.0f);
        omni->setRange(7.0f);
        root()->addChild(_omniEntity);

        // ------ The decals ------
        _sweep = addDecal("Sweep", _splat[0].get(), Color(1.0f, 0.55f, 0.1f, 1.0f), Vector3(0.0f, 1.4f, 0.15f),
            Vector3(0.0f, 0.0f, 0.0f), Vector3(3.0f, 3.2f, 3.0f));
        _sweep->setAngleFade(0.3f);
        _sweep->setEdgeFade(0.05f);

        addDecal("Red", _splat[1].get(), Color(0.85f, 0.1f, 0.1f, 1.0f), Vector3(-3.6f, 0.0f, 1.6f),
            Vector3(0.0f, 20.0f, 0.0f), Vector3(2.2f, 1.0f, 2.2f))->setPriority(0);
        addDecal("Green", _splat[2].get(), Color(0.15f, 0.75f, 0.2f, 1.0f), Vector3(-2.8f, 0.0f, 2.1f),
            Vector3(0.0f, 140.0f, 0.0f), Vector3(2.0f, 1.0f, 2.0f))->setPriority(1);
        addDecal("Blue", _splat[0].get(), Color(0.15f, 0.3f, 0.95f, 1.0f), Vector3(-3.2f, 0.0f, 2.7f),
            Vector3(0.0f, 260.0f, 0.0f), Vector3(1.8f, 1.0f, 1.8f))->setPriority(2);

        // On the wall: the box's +Y turned to face out of it (+Z).
        for (const Vector3& position : {Vector3(-2.6f, 2.8f, -4.0f), Vector3(2.9f, 1.6f, -4.0f)}) {
            DecalComponent* scorch = addDecal("Scorch", _scorch.get(), Color(1.0f, 1.0f, 1.0f, 1.0f), position,
                Vector3(90.0f, 0.0f, 0.0f), Vector3(1.6f, 0.6f, 1.6f));
            scorch->setNormalMap(_crater.get());
        }
        DecalComponent* floorScorch = addDecal("FloorScorch", _scorch.get(), Color(1.0f, 1.0f, 1.0f, 1.0f),
            Vector3(3.3f, 0.0f, 2.6f), Vector3(0.0f, 0.0f, 0.0f), Vector3(1.4f, 0.6f, 1.4f));
        floorScorch->setNormalMap(_crater.get());

        // The heart, projected from the front (+Z) onto the sphere.
        _heartDecal = addDecal("Heart", heart, Color(1.0f, 1.0f, 1.0f, 1.0f), Vector3(-1.8f, 1.1f, 0.6f),
            Vector3(90.0f, 0.0f, 0.0f), Vector3(0.9f, 1.4f, 0.9f));
        _heartDecal->setAngleFade(0.2f);

        Entity* camera = createCamera(Vector3(1.5f, 3.6f, 7.5f));
        camera->findComponent<CameraComponent>()->camera()->setClearColor(Color(0.5f, 0.6f, 0.75f, 1.0f));
        addOrbitControls(camera, Vector3(0.0f, 0.8f, 0.0f));

        animate();
        spdlog::info("Keys: 1 decals on / off, 2 the sphere receives decals / not, 3 pause");
        return true;
    }

    void update(const float dt) override
    {
        if (!_paused) {
            _time += dt;
            animate();
        }
        const auto* keyboard = engine()->keyboard();
        if (!keyboard) {
            return;
        }
        if (keyboard->wasPressed(Key::Digit1)) {
            _decalsOn = !_decalsOn;
            for (DecalComponent* decal : _decals) {
                decal->setEnabled(_decalsOn);
            }
            spdlog::info("Decals {}", _decalsOn ? "on" : "off");
        } else if (keyboard->wasPressed(Key::Digit2)) {
            _sphereMaterial->setReceiveDecals(!_sphereMaterial->receiveDecals());
            spdlog::info("The sphere {} decals", _sphereMaterial->receiveDecals() ? "receives" : "does not receive");
        } else if (keyboard->wasPressed(Key::Digit3)) {
            _paused = !_paused;
        }
    }

private:
    DecalComponent* addDecal(const char* name, Texture* texture, const Color& color, const Vector3& position,
        const Vector3& eulerAngles, const Vector3& size)
    {
        auto* entity = new Entity();
        entity->setEngine(engine());
        entity->setName(name);
        auto* decal = static_cast<DecalComponent*>(entity->addComponent<DecalComponent>());
        decal->setTexture(texture);
        decal->setColor(color);
        entity->setLocalPosition(position);
        entity->setLocalEulerAngles(eulerAngles.getX(), eulerAngles.getY(), eulerAngles.getZ());
        entity->setLocalScale(size);
        root()->addChild(entity);
        _decals.push_back(decal);
        return decal;
    }

    void animate()
    {
        const float sweep = std::sin(_time / kSweepPeriod * 2.0f * std::numbers::pi_v<float>);
        _sweep->entity()->setLocalPosition(sweep * 3.2f, 1.4f, 0.15f);
        // Turned about its projection axis (world +Z), after the quarter turn that points it there.
        _heartDecal->entity()->setLocalRotation(Quaternion::fromEulerAngles(90.0f, 0.0f, 0.0f) *
            Quaternion::fromAxisAngle(Vector3(0.0f, 0.0f, 1.0f), _time * 20.0f));
        const float orbit = _time / kOrbitPeriod * 2.0f * std::numbers::pi_v<float>;
        _omniEntity->setLocalPosition(std::cos(orbit) * 3.0f, 1.6f, std::sin(orbit) * 2.2f + 0.6f);
    }

    std::unique_ptr<Asset> _helipad;
    std::unique_ptr<Asset> _bricksColor;
    std::unique_ptr<Asset> _bricksNormal;
    std::unique_ptr<Asset> _heart;
    std::shared_ptr<Texture> _splat[3];
    std::shared_ptr<Texture> _scorch;
    std::shared_ptr<Texture> _crater;
    std::shared_ptr<StandardMaterial> _floorMaterial;
    std::shared_ptr<StandardMaterial> _sphereMaterial;
    std::shared_ptr<StandardMaterial> _boxMaterial;
    std::shared_ptr<StandardMaterial> _capsuleMaterial;
    std::shared_ptr<StandardMaterial> _wallMaterial;
    std::vector<DecalComponent*> _decals;
    DecalComponent* _sweep = nullptr;
    DecalComponent* _heartDecal = nullptr;
    Entity* _omniEntity = nullptr;
    float _time = 0.0f;
    bool _decalsOn = true;
    bool _paused = false;
};

VISUTWIN_EXAMPLE_MAIN(ClusteredDecalsExample)

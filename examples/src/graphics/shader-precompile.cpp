// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 17.11.2026
//
// Port of upstream's graphics/shader-precompile example.
//
// Many StandardMaterial variants on rings of spheres around the camera, their shaders and
// pipelines prepared in parallel before the first frame and after each ring (Engine::precompile).
// Every material overrides the user hooks with a value drawn at start, so each run compiles every
// shader and pipeline anew and no cache hides the cost.
//
// Keys stand in for upstream's control panel:
//   A   adds a ring of 24 materials (precompiled first when precompile is on)
//   P   precompile on / off (on to begin with), for the next ring added
//   F   precompile with frustum culling on / off (off): only what the camera sees
//   O   camera rotation on / off
//   I   logs the stats: shaders, pipelines, the last precompile's time and the stalls
//
// DEVIATIONS:
// - no progress bar: nothing renders during a precompile, so the progress is logged.
// - the settings apply to the next ring added; the first load always precompiles.
// - the diffuse detail map is a detail NORMAL map (the only one here), anisotropy is a GGX lobe,
//   and refraction is transmission at an IOR of 1.5 (upstream's refractionIndex is eta).
// - sheen is a colour with roughness: there is no useSheen switch.
// - the examples render at one pixel per point, not upstream's ratio of 2.
//
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <numbers>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "framework/components/light/lightComponent.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/input/keyboard.h"
#include "scene/constants.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

namespace
{
    constexpr int kRingCount = 24;
    constexpr float kRingRadius = 7.0f;
    constexpr float kRingStep = 1.6f;

// Park-Miller, as upstream's, so every run makes the same materials.
    class MinStd
    {
    public:
        double operator()()
        {
            _seed = (_seed * 16807u) % 2147483647u;
            return static_cast<double>(_seed - 1u) / 2147483646.0;
        }

    private:
        uint64_t _seed = 1234u;
    };
}

class ShaderPrecompileExample final: public ExampleApp
{
public:
    ShaderPrecompileExample(): ExampleApp({}) {}

protected:
    bool create() override
    {
        _helipad = std::make_unique<Asset>("helipad-env-atlas", AssetType::TEXTURE,
            assetPath("cubemaps/helipad-env-atlas.png"),
            AssetData{.type = TextureType::TEXTURETYPE_RGBP, .mipmaps = false});
        for (const char* name : {"seaside-rocks01-color.jpg", "normal-map.png", "seaside-rocks01-ao.jpg",
                 "seaside-rocks01-diffuse-alpha.png", "heart.png"}) {
            _textureAssets.push_back(std::make_unique<Asset>(name, AssetType::TEXTURE,
                assetPath(std::string("textures/") + name)));
        }
        _color = _textureAssets[0]->resourceAs<Texture>();
        _normal = _textureAssets[1]->resourceAs<Texture>();
        _ao = _textureAssets[2]->resourceAs<Texture>();
        _alpha = _textureAssets[3]->resourceAs<Texture>();
        _emissive = _textureAssets[4]->resourceAs<Texture>();
        if (!_color || !_normal || !_ao || !_alpha || !_emissive) {
            spdlog::error("shader-precompile: a texture failed to load");
            return false;
        }
        _normal->setAddressU(ADDRESS_REPEAT);
        _normal->setAddressV(ADDRESS_REPEAT);

        if (Texture* envAtlas = _helipad->resourceAs<Texture>()) {
            scene()->setEnvAtlas(envAtlas);
        }
        scene()->setSkyboxMip(1);
        scene()->setSkyboxIntensity(0.6f);

        std::random_device device;
        _runSeed = std::to_string(1.0 + std::uniform_real_distribution<double>(0.0, 1.0)(device)) + "e-30";

        addRing(kRingCount);
        addRing(kRingCount);

        _groundMaterial = std::make_shared<StandardMaterial>();
        _groundMaterial->setDiffuse(Color(0.4f, 0.4f, 0.45f, 1.0f));
        makeShadersUnique(*_groundMaterial);
        Entity* ground = createPrimitive("plane", _groundMaterial.get(), Vector3(0.0f, -0.9f, 0.0f),
            Vector3(30.0f, 1.0f, 30.0f));
        ground->setName("Ground");

        _camera = createCamera(Vector3(0.0f, 0.8f, 0.0f));
        _camera->setName("Camera");
        if (auto* component = _camera->findComponent<CameraComponent>(); component && component->camera()) {
            component->setToneMapping(TONEMAP_NEUTRAL);
            component->camera()->setFov(60.0f);
        }

        Entity* sun = createDirectionalLight(Vector3(50.0f, 30.0f, 0.0f), Color(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, true);
        sun->setName("Sun");
        if (auto* light = sun->findComponent<LightComponent>()) {
            light->setShadowResolution(2048);
            light->setShadowDistance(30.0f);
            light->setShadowBias(0.2f);
            light->setShadowNormalBias(0.05f);
        }

        auto* lamp = new Entity();
        lamp->setName("Lamp");
        lamp->setEngine(engine());
        lamp->setLocalPosition(0.0f, 4.0f, 0.0f);
        auto* lampLight = static_cast<LightComponent*>(lamp->addComponent<LightComponent>());
        lampLight->setType(LightType::LIGHTTYPE_OMNI);
        lampLight->setColor(Color(1.0f, 0.8f, 0.6f, 1.0f));
        lampLight->setRange(14.0f);
        lampLight->setIntensity(2.0f);
        lampLight->setCastShadows(true);
        lampLight->setShadowBias(0.2f);
        lampLight->setShadowNormalBias(0.05f);
        root()->addChild(lamp);

// Logged: nothing renders while a precompile runs.
        engine()->on("precompile:start", [this]() {
            _precompiling = true;
            _loggedProgress = -1;
            spdlog::info("Compiling shaders... 0%");
        });
        engine()->on("precompile:progress", [this](const float progress) {
            const int percent = static_cast<int>(progress * 100.0f);
            if (percent / 25 > _loggedProgress / 25 || percent == 100) {
                _loggedProgress = percent;
                spdlog::info("Compiling shaders... {}%", percent);
            }
        });

        precompile("Loading");
        spdlog::info("shader-precompile: A adds a ring of materials, P precompile, F frustum culling, O rotation, "
            "I stats");
        return true;
    }

    void update(const float dt) override
    {
        if (const auto* keyboard = engine()->keyboard()) {
            if (keyboard->wasPressed(Key::A)) {
                addRing(kRingCount);
                precompile("Added materials");
            }
            if (keyboard->wasPressed(Key::P)) {
                _precompile = !_precompile;
                spdlog::info("Precompile {}", _precompile ? "on" : "off");
            }
            if (keyboard->wasPressed(Key::F)) {
                _frustumCulling = !_frustumCulling;
                spdlog::info("Precompile frustum culling {}", _frustumCulling ? "on" : "off");
            }
            if (keyboard->wasPressed(Key::O)) {
                _rotate = !_rotate;
            }
            if (keyboard->wasPressed(Key::I)) {
                const auto counts = engine()->graphicsDevice()->liveResourceCounts();
                spdlog::info("Shaders {}, render pipelines {}, precompile {}, stalls {:.0f} ms", counts.shaders,
                    counts.renderPipelines, _precompileTime, _stallTime);
            }
        }
        if (_rotate) {
            _yaw += dt * 15.0f;
            _camera->setLocalEulerAngles(0.0f, _yaw, 0.0f);
        }
    }

// Stalls: frames that created shaders or pipelines outside a precompile, and the few after, by
// how much longer than a usual frame they took.
    void postRender() override
    {
        const auto now = std::chrono::steady_clock::now();
        const double frameTime = _lastFrame.time_since_epoch().count() > 0
            ? std::chrono::duration<double, std::milli>(now - _lastFrame).count() : _usualFrameTime;
        _lastFrame = now;

        const auto counts = engine()->graphicsDevice()->liveResourceCounts();
        const std::pair<int, int> current{counts.shaders, counts.renderPipelines};
        if (current != _lastCounts && !_precompiling) {
            _stallFrames = 4;
        }
        _lastCounts = current;
        if (_stallFrames > 0) {
            --_stallFrames;
            _stallTime += std::max(0.0, frameTime - _usualFrameTime);
        } else if (!_precompiling) {
            _usualFrameTime += (frameTime - _usualFrameTime) * 0.1;
        }
    }

    void destroy() override
    {
        _materials.clear();
    }

private:
// Both stages' user hooks carry the run's value, in a way the compiler cannot fold away.
    void makeShadersUnique(StandardMaterial& material) const
    {
        material.setShaderChunk("forward-vertex-local",
            "void forwardLocalVertex(inout float3 position, inout float3 normal, inout float4 tangent, "
            "float2 uv0, float2 uv1)\n{\n    position.x += " + _runSeed + ";\n}\n");
        material.setShaderChunk("forward-fragment-user",
            "float3 forwardUserLitColor(float3 color, float3 albedo, float3 worldNormal, float3 worldPos)\n"
            "{ return color; }\n"
            "float forwardUserFogFactor(float fogFactor, float3 worldPos) { return fogFactor; }\n"
            "float3 forwardUserFragmentEnd(float3 color, float3 worldPos, float3 worldNormal)\n"
            "{ return color + float3(" + _runSeed + ", 0.0, 0.0); }\n");
    }

    // A combination of features not used yet.
    uint32_t nextMask()
    {
        for (;;) {
            uint32_t mask = 0;
            const int count = 3 + static_cast<int>(std::floor(_random() * 3.0));
            for (int i = 0; i < count; ++i) {
                mask |= 1u << static_cast<int>(std::floor(_random() * kFeatureCount));
            }
            if (_usedMasks.insert(mask).second) {
                return mask;
            }
        }
    }

    void applyFeature(StandardMaterial& m, const int feature) const
    {
        switch (feature) {
        case 0: m.setDiffuseMap(_color); break;
        case 1: m.setNormalMap(_normal); break;
        case 2: m.setAoMap(_ao); break;
        case 3:
            m.setUseMetalness(true);
            m.setMetalness(0.8f);
            m.setMetalnessMap(_ao);
            break;
        case 4:
            m.setClearCoat(0.8f);
            m.setClearCoatGloss(0.9f);
            break;
        case 5:
            m.setSheenColor(Color(0.8f, 0.3f, 0.3f, 1.0f));
            m.setSheenRoughness(0.5f);
            break;
        case 6:
            m.setIridescenceIntensity(1.0f);
            m.setIridescenceThicknessMax(600.0f);
            break;
        case 7:
            m.setEmissiveMap(_emissive);
            m.setEmissive(Color(1.0f, 1.0f, 1.0f, 1.0f));
            break;
        case 8:
            m.setAlphaMode(AlphaMode::MASK);
            m.setOpacityMap(_alpha);
            m.setAlphaCutoff(0.5f);
            break;
        case 9:
            m.setBlendState(std::make_shared<BlendState>(BlendState::alphaBlend()));
            m.setDepthState(std::make_shared<DepthState>(DepthState::noWrite()));
            m.setTransparent(true);
            m.setOpacity(0.6f);
            break;
        case 10: m.setGlossMap(_ao); break;
        case 11:
            m.setEnableGGXSpecular(true);
            m.setAnisotropy(0.8f);
            break;
        case 12:
            m.setDetailNormalMap(_normal);
            m.setDetailNormalTransform(TextureTransform{.tiling = Vector2(4.0f, 4.0f)});
            break;
        case 13:
            m.setCullMode(CullMode::CULLFACE_NONE);
            m.setTwoSidedLighting(true);
            break;
        case 14:
            m.setOpacityDitherMode(DitherMode::DITHER_BAYER8);
            m.setOpacity(0.7f);
            break;
        case 15:
            m.setTransmissionFactor(0.5f);
            m.setRefractionIndex(1.5f);
            break;
        default: break;
        }
    }

    void addRing(const int count)
    {
        const float y = static_cast<float>(_ringIndex) * kRingStep;
        for (int i = 0; i < count; ++i) {
            auto material = std::make_shared<StandardMaterial>();
            const float r = static_cast<float>(0.3 + 0.7 * _random());
            const float g = static_cast<float>(0.3 + 0.7 * _random());
            const float b = static_cast<float>(0.3 + 0.7 * _random());
            material->setDiffuse(Color(r, g, b, 1.0f));
            material->setGloss(static_cast<float>(0.4 + 0.5 * _random()));
            const uint32_t mask = nextMask();
            for (int feature = 0; feature < kFeatureCount; ++feature) {
                if (mask & (1u << feature)) {
                    applyFeature(*material, feature);
                }
            }
            makeShadersUnique(*material);

            const double angle = (static_cast<double>(i) + (_ringIndex % 2) * 0.5) / count * std::numbers::pi * 2.0;
            Entity* sphere = createPrimitive("sphere", material.get(),
                Vector3(static_cast<float>(std::sin(angle)) * kRingRadius, y,
                    static_cast<float>(std::cos(angle)) * kRingRadius),
                Vector3(1.3f, 1.3f, 1.3f));
            sphere->setName("ring" + std::to_string(_ringIndex) + "-" + std::to_string(i));
            const auto pitch = static_cast<float>(_random() * 360.0);
            const auto yaw = static_cast<float>(_random() * 360.0);
            sphere->setLocalEulerAngles(pitch, yaw, 0.0f);
            _materials.push_back(std::move(material));
        }
        ++_ringIndex;
    }

    void precompile(const std::string& step)
    {
        if (!_precompile) {
            _precompileTime = "off";
            return;
        }
        _precompileTime = "compiling";
        engine()->precompile({.frustumCulling = _frustumCulling}, [this, step](const PrecompileStats& stats) {
            _precompileTime = std::to_string(static_cast<int>(stats.time)) + " ms";
            _precompiling = false;
            _stallFrames = 4;
            spdlog::info("Precompile {}: {} programs, {} shaders, {} pipelines, {:.0f} ms", step, stats.programs,
                stats.shaders, stats.pipelines, stats.time);
        });
    }

    static constexpr int kFeatureCount = 16;

    std::unique_ptr<Asset> _helipad;
    std::vector<std::unique_ptr<Asset>> _textureAssets;
    Texture* _color = nullptr;
    Texture* _normal = nullptr;
    Texture* _ao = nullptr;
    Texture* _alpha = nullptr;
    Texture* _emissive = nullptr;

    std::vector<std::shared_ptr<StandardMaterial>> _materials;
    std::shared_ptr<StandardMaterial> _groundMaterial;
    Entity* _camera = nullptr;
    std::string _runSeed;
    MinStd _random;
    std::set<uint32_t> _usedMasks;
    int _ringIndex = 0;
    float _yaw = 0.0f;

    bool _precompile = true;
    bool _frustumCulling = false;
    bool _rotate = true;
    bool _precompiling = false;
    int _loggedProgress = -1;
    std::string _precompileTime = "-";

    std::chrono::steady_clock::time_point _lastFrame{};
    double _usualFrameTime = 1000.0 / 60.0;
    int _stallFrames = 0;
    double _stallTime = 0.0;
    std::pair<int, int> _lastCounts{0, 0};
};

VISUTWIN_EXAMPLE_MAIN(ShaderPrecompileExample)

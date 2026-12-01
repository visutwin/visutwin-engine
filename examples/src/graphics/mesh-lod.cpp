// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// An original scene: upstream has no mesh simplification, so there is no example to port. It
// shows generateRenderLods simplifying a dense model into levels of detail and choosing a
// level by camera distance, each level taking over where its error projects to under a pixel.
//
// A field of 4 x 8 Stanford dragons (the model of loaders/compressed-meshes), 1.6 of the model's
// width apart, on a grey ground receiving shadows. Every dragon is given the same generated
// chain (one MeshLodCache): up to five levels after the source, each with half the triangles
// of the one before, switching where its error is one pixel on a 1080-pixel-high view of the
// camera's field of view, with a crossfade over 15% of each switch distance. The scene is lit by
// the helipad environment and a shadow-casting directional light of 1.5.
//
// The camera, a model height up and looking down the field, dollies from in front of the first
// row to beyond the last and back over 24 seconds, so the nearest dragons draw their source
// while the far rows step down through the levels; the HUD's triangle count shows the saving.
//
// Keys:
//   1  levels tinted by number (green, yellow, orange, red, magenta, violet) / their own material
//   2  generated levels on / off (on): off, every dragon draws its source
//   3  pause / resume the dolly
// VISUTWIN_MESH_LOD_TINT=1 starts tinted and VISUTWIN_MESH_LOD_OFF=1 without levels (for captures).
//
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <string>
#include <unordered_map>
#include <vector>

#include "exampleApp.h"
#include "core/shape/boundingBox.h"
#include "framework/assets/asset.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderLods.h"
#include "scene/camera.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

namespace
{
    constexpr int kColumns = 4;
    constexpr int kRows = 8;
    constexpr float kSpacing = 1.6f;          // model widths
    constexpr float kDollyPeriod = 24.0f;     // seconds, there and back

    const std::array<Color, 6> kLevelColors = {Color(0.2f, 0.8f, 0.25f, 1.0f), Color(0.95f, 0.85f, 0.15f, 1.0f),
        Color(0.95f, 0.5f, 0.1f, 1.0f), Color(0.9f, 0.15f, 0.15f, 1.0f), Color(0.9f, 0.2f, 0.8f, 1.0f),
        Color(0.45f, 0.25f, 0.9f, 1.0f)};
}

class MeshLodExample final : public ExampleApp
{
public:
    MeshLodExample() : ExampleApp({}) {}

protected:
    bool create() override
    {
        _helipad = std::make_unique<Asset>("helipad-env-atlas", AssetType::TEXTURE,
            assetPath("cubemaps/helipad-env-atlas.png"),
            AssetData{.type = TextureType::TEXTURETYPE_RGBP, .mipmaps = false});
        _model = std::make_unique<Asset>("dragon", AssetType::CONTAINER, assetPath("models/stanford-dragon.glb"));
        Texture* helipad = _helipad->resourceAs<Texture>();
        ContainerResource* container = _model->resourceAs<ContainerResource>();
        if (!helipad || !container) {
            spdlog::error("Failed to load cubemaps/helipad-env-atlas.png or models/stanford-dragon.glb");
            return false;
        }
        scene()->setEnvAtlas(helipad);
        scene()->setSkyboxMip(1);
        scene()->setSkyboxIntensity(0.4f);

        for (size_t level = 0; level < kLevelColors.size(); ++level) {
            auto material = std::make_shared<StandardMaterial>();
            material->setDiffuse(kLevelColors[level]);
            material->setUseMetalness(true);
            material->setMetalness(0.0f);
            material->setGloss(0.5f);
            _tints.push_back(std::move(material));
        }

        // The field, centred across x and running away from the camera down -z.
        for (int row = 0; row < kRows; ++row) {
            for (int column = 0; column < kColumns; ++column) {
                Entity* dragon = container->instantiateRenderEntity();
                if (!dragon) {
                    spdlog::error("Failed to instantiate the dragon");
                    return false;
                }
                dragon->setEngine(engine());
                dragon->setName("Dragon-" + std::to_string(row) + "-" + std::to_string(column));
                root()->addChild(dragon);
                _dragons.push_back(dragon);
            }
        }
        _bounds = entityBounds(_dragons.front());
        const Vector3 size = _bounds.halfExtents() * 2.0f;
        _step = std::max(size.getX(), size.getZ()) * kSpacing;
        for (int row = 0; row < kRows; ++row) {
            for (int column = 0; column < kColumns; ++column) {
                Entity* dragon = _dragons[static_cast<size_t>(row * kColumns + column)];
                // Standing on the ground at y = 0.
                dragon->setLocalPosition((static_cast<float>(column) - (kColumns - 1) * 0.5f) * _step,
                    -(_bounds.center().getY() - _bounds.halfExtents().getY()), -static_cast<float>(row) * _step);
            }
        }

        _ground = std::make_shared<StandardMaterial>();
        _ground->setDiffuse(Color(0.5f, 0.5f, 0.5f, 1.0f));
        const float groundSize = _step * static_cast<float>(std::max(kColumns, kRows) + 4);
        Entity* ground = createPrimitive("plane", _ground.get(), Vector3(0.0f, 0.0f, -0.5f * _step * (kRows - 1)),
            Vector3(groundSize, 1.0f, groundSize));
        ground->setName("Ground");
        if (auto* render = ground->findComponent<RenderComponent>()) {
            render->setCastShadows(false);
        }

        Entity* light = createDirectionalLight(Vector3(-50.0f, 30.0f, 0.0f), Color(1.0f, 1.0f, 1.0f, 1.0f), 1.5f);
        if (auto* lightComponent = light->findComponent<LightComponent>()) {
            lightComponent->setCastShadows(true);
            lightComponent->setShadowDistance(_step * 12.0f);
            lightComponent->setShadowResolution(2048);
        }

        _cameraEntity = createCamera(Vector3(0.0f, size.getY(), _step));
        _cameraComponent = _cameraEntity->findComponent<CameraComponent>();
        _cameraComponent->camera()->setClearColor(Color(0.55f, 0.65f, 0.8f, 1.0f));
        _cameraComponent->camera()->setFarClip(_step * 60.0f);
        placeCamera();

        if (const char* value = std::getenv("VISUTWIN_MESH_LOD_TINT"); value && value[0] == '1') {
            _tinted = true;
        }
        if (const char* value = std::getenv("VISUTWIN_MESH_LOD_OFF"); value && value[0] == '1') {
            _levelsOn = false;
        }
        applyLevels();
        spdlog::info("Keys: 1 tint the levels, 2 generated levels on / off, 3 pause the dolly");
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
        if (keyboard->wasPressed(Key::Digit1)) {
            _tinted = !_tinted;
            applyTint();
        } else if (keyboard->wasPressed(Key::Digit2)) {
            _levelsOn = !_levelsOn;
            applyLevels();
        } else if (keyboard->wasPressed(Key::Digit3)) {
            _paused = !_paused;
        }
    }

private:
    struct Generated
    {
        RenderComponent* render = nullptr;
        RenderLods lods;
    };

    void placeCamera()
    {
        // A cosine from in front of the first row to beyond the last and back: slow at the ends.
        const float nearZ = _step * 1.5f;
        const float farZ = -_step * static_cast<float>(kRows + 1);
        const float phase = 0.5f - 0.5f * std::cos(_time / kDollyPeriod * 2.0f * std::numbers::pi_v<float>);
        const float z = nearZ + (farZ - nearZ) * phase;
        const float height = _bounds.halfExtents().getY() * 2.0f;
        _cameraEntity->setLocalPosition(0.0f, height, z);
        _cameraEntity->lookAt(Vector3(0.0f, height * 0.5f, z - _step * 4.0f));
    }

    void applyLevels()
    {
        // Back to the sources first, untinted, so the tint is applied to what is there now.
        const bool tinted = _tinted;
        _tinted = false;
        applyTint();
        for (const Generated& generated : _generated) {
            removeRenderLods(*generated.render, generated.lods);
        }
        _generated.clear();

        if (_levelsOn) {
            RenderLodOptions options;
            options.simplify.maxLevels = static_cast<int>(kLevelColors.size()) - 1;
            options.distances.verticalFovDegrees = _cameraComponent ? _cameraComponent->camera()->fov() : 45.0f;
            size_t triangles = 0;
            for (Entity* dragon : _dragons) {
                for (RenderComponent* render : dragon->findComponents<RenderComponent>()) {
                    _generated.push_back({render, generateRenderLods(*render, options, &_cache)});
                }
            }
            for (const MeshInstance* source : _generated.empty() ? std::vector<MeshInstance*>{}
                                                                  : _generated.front().lods.sources) {
                triangles += static_cast<size_t>(source->mesh()->getPrimitive().count / 3);
            }
            if (!_generated.empty()) {
                const RenderLods& first = _generated.front().lods;
                std::string levels = std::to_string(triangles);
                for (const MeshInstance* level : first.levels) {
                    levels += " / " + std::to_string(level->mesh()->getPrimitive().count / 3);
                }
                spdlog::info("Generated levels of the dragon (triangles): {}; first switch at {:.1f} units",
                    levels, first.sources.empty() ? 0.0f : first.sources.front()->visibilityRange().fadeOutStart);
            }
        } else {
            spdlog::info("Generated levels off: every dragon draws its source");
        }
        _tinted = tinted;
        applyTint();
    }

    void applyTint()
    {
        for (Generated& generated : _generated) {
            for (MeshInstance* source : generated.lods.sources) {
                if (_tinted) {
                    if (!_originals.contains(source)) {
                        _originals[source] = {source->material(), source->materialShared()};
                    }
                    source->setMaterial(_tints[0].get());
                } else if (const auto found = _originals.find(source); found != _originals.end()) {
                    restore(source, found->second);
                }
            }
            for (size_t i = 0; i < generated.lods.levels.size(); ++i) {
                MeshInstance* level = generated.lods.levels[i];
                if (_tinted) {
                    if (!_originals.contains(level)) {
                        _originals[level] = {level->material(), level->materialShared()};
                    }
                    const size_t number = std::min(static_cast<size_t>(generated.lods.levelNumbers[i]),
                        _tints.size() - 1);
                    level->setMaterial(_tints[number].get());
                } else if (const auto found = _originals.find(level); found != _originals.end()) {
                    restore(level, found->second);
                }
            }
        }
        if (!_tinted) {
            _originals.clear();
        }
    }

    std::unique_ptr<Asset> _helipad;
    std::unique_ptr<Asset> _model;
    std::vector<Entity*> _dragons;
    std::vector<std::shared_ptr<StandardMaterial>> _tints;
    std::shared_ptr<StandardMaterial> _ground;
    std::vector<Generated> _generated;
    // A material the tint replaced, with the ownership the instance held of it.
    struct Original
    {
        Material* material = nullptr;
        std::shared_ptr<Material> owned;
    };
    static void restore(MeshInstance* instance, const Original& original)
    {
        if (original.owned) {
            instance->setMaterial(original.owned);
        } else {
            instance->setMaterial(original.material);
        }
    }
    std::unordered_map<const MeshInstance*, Original> _originals;
    MeshLodCache _cache;
    BoundingBox _bounds;
    float _step = 1.0f;

    Entity* _cameraEntity = nullptr;
    CameraComponent* _cameraComponent = nullptr;
    float _time = 0.0f;
    bool _tinted = false;
    bool _levelsOn = true;
    bool _paused = false;
};

VISUTWIN_EXAMPLE_MAIN(MeshLodExample)

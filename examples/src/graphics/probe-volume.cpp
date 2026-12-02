// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
// Port of upstream graphics/probe-volume.
//
// A concrete pavilion lit by a probe volume with three baked lighting presets (upstream's
// concrete-pavilion-probes.bin); the glowing objects are emissive meshes that light the scene
// only through the probes, and four characters walk on a layer the probes do not capture.
//
// Keys stand in for upstream's controls panel:
//   1 / 2 / 3  the preset: day, sunset, night
//   P          the probes on / off
//   H          the SH sharpening on / off
//   L          the leak reduction on / off
//   V          the visibility on / off
//   O          the reflection occlusion on / off
//   F          the probe format, RGBA16F / RGBA8
//   - / =      the normal bias -/+ 0.1
//   G          show the probes: each sphere shows its probe as stored, invalid probes red, a line
//              from each moved probe to where it was captured
//   C          the characters on / off
//   B          bake the preset again from the captured geometry (capturing it first), 2 bounces
//   K          capture the geometry again and bake every preset
//   S          the source of a bake, the captured geometry / the scene rendered from each probe
//   D          save every preset's probes to concrete-pavilion-probes.bin in the working directory
// VISUTWIN_PROBE_PRESET=n starts at preset n; VISUTWIN_PROBE_BAKE=1 bakes every preset at start
// (VISUTWIN_PROBE_SOURCE=scene from the rendered scene); VISUTWIN_PROBE_SAVE=<file> saves when a
// bake ends; VISUTWIN_PROBE_BOUNCES=n; VISUTWIN_PROBES=0 starts with the probes off;
// VISUTWIN_PROBE_SHOW=1 with them shown.
//
// DEVIATIONS:
// - upstream's box gizmo, probe preview and Baking panel settings are not ported; the box and the
//   spacing are the file's.
// - the camera is the examples' orbit controls around upstream's focus point.
//
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "exampleApp.h"
#include "extras/probeVolume/probeVolume.h"
#include "extras/probeVolume/probeVolumeBaker.h"
#include "extras/script/cameraControls.h"
#include "framework/assets/asset.h"
#include "framework/batching/batchGroup.h"
#include "framework/batching/batchManager.h"
#include "framework/components/anim/animComponent.h"
#include "framework/components/anim/animComponentSystem.h"
#include "framework/parsers/glbContainerResource.h"
#include "scene/composition/layerComposition.h"
#include "scene/constants.h"
#include "scene/layer.h"
#include "scene/graphics/dynamicSkyEffect.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"

using namespace visutwin::canvas;

namespace
{
    // The layer of the characters and the other dynamic objects, which the probes do not capture.
    constexpr int LAYERID_DYNAMIC = 100;

    constexpr int kPavilionBatchGroup = 1;

// Dimmed so tone mapping keeps their colour; the probes captured them at this brightness.
    constexpr float kEmissiveScale = 0.25f;

    constexpr float kWalkSpeed = 1.0f;

// A preset's dynamic sky settings it is baked with, plus its unbaked probe intensity and bloom.
    struct Preset
    {
        float elevation;
        float rotation;
        float sunIntensity;
        float luminance;
        float intensity;
        float bloom;
    };

    std::shared_ptr<AnimTrack> firstAnimTrack(Asset* asset)
    {
        auto* glb = asset ? dynamic_cast<GlbContainerResource*>(asset->resourceAs<ContainerResource>()) : nullptr;
        if (!glb || glb->animTracks().empty()) {
            return nullptr;
        }
        return glb->animTracks().begin()->second;
    }

    std::vector<uint8_t> readFile(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(file), {});
    }
}

class ProbeVolumeExample final: public ExampleApp
{
public:
    ProbeVolumeExample(): ExampleApp({}) {}

protected:
    void configure(AppOptions& options) override
    {
        options.registerComponentSystem<AnimComponentSystem>();
    }

    bool create() override
    {
        _pavilionAsset = std::make_unique<Asset>("concrete-pavilion", AssetType::CONTAINER,
            assetPath("models/concrete-pavilion.glb"));
        _bitmojiAsset = std::make_unique<Asset>("bitmoji", AssetType::CONTAINER, assetPath("models/bitmoji.glb"));
        _walkAsset = std::make_unique<Asset>("walk", AssetType::CONTAINER, assetPath("animations/bitmoji/walk.glb"));
        auto* pavilionContainer = _pavilionAsset->resourceAs<ContainerResource>();
        auto* bitmojiContainer = _bitmojiAsset->resourceAs<ContainerResource>();
        const auto walk = firstAnimTrack(_walkAsset.get());
        if (!pavilionContainer || !bitmojiContainer || !walk) {
            spdlog::error("Failed to load the pavilion, the character or its walk");
            return false;
        }

        if (const char* preset = std::getenv("VISUTWIN_PROBE_PRESET")) {
            _preset = std::clamp(std::atoi(preset), 0, 2);
        }
        if (const char* probes = std::getenv("VISUTWIN_PROBES"); probes && std::atoi(probes) == 0) {
            _probesEnabled = false;
        }
        if (const char* source = std::getenv("VISUTWIN_PROBE_SOURCE"); source && std::strcmp(source, "scene") == 0) {
            _source = ProbeSource::Scene;
        }
        if (const char* bounces = std::getenv("VISUTWIN_PROBE_BOUNCES")) {
            _bounces = static_cast<uint32_t>(std::max(0, std::atoi(bounces)));
        }
        if (const char* save = std::getenv("VISUTWIN_PROBE_SAVE")) {
            _savePath = save;
        }

// Between the world's opaque and transparent sublayers.
        const auto layers = scene()->layers();
        const auto worldLayer = layers->getLayerById(LAYERID_WORLD);
        auto dynamicLayer = std::make_shared<Layer>("Dynamic", LAYERID_DYNAMIC);
        layers->insert(dynamicLayer, layers->getTransparentIndex(worldLayer));

// Its direction, colour and intensity come from the dynamic sky.
        _sun = createDirectionalLight(Vector3(0.0f, 0.0f, 0.0f), Color(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, true);
        _sun->setName("Sun");
        auto* sunLight = _sun->findComponent<LightComponent>();
        sunLight->setShadowType(SHADOW_PCF3_32F);
        sunLight->setShadowResolution(2048);
        sunLight->setShadowBias(0.2f);
        sunLight->setShadowNormalBias(0.05f);
        sunLight->setLayers({LAYERID_WORLD, LAYERID_DYNAMIC});

// Batched by material, so the probes capture it with few draw calls.
        engine()->batcher()->addGroup(BatchGroup(kPavilionBatchGroup, "Pavilion", false, 100.0f, {LAYERID_WORLD}));
        Entity* pavilion = pavilionContainer->instantiateRenderEntity();
        std::set<StandardMaterial*> emissive;
        BoundingBox pavilionBox;
        bool boxEmpty = true;
        for (auto* render : pavilion->findComponents<RenderComponent>()) {
            render->setCastShadows(true);
            render->setReceiveShadows(true);
            for (auto* meshInstance : render->meshInstances()) {
                auto* material = dynamic_cast<StandardMaterial*>(meshInstance->material());
                if (material && material->emissiveIntensity() > 1.0f) {
                    emissive.insert(material);
                }
                if (material) {
                    _probeLitMaterials.insert(material);
                }
            }
        }
        for (StandardMaterial* material : emissive) {
            material->setEmissiveIntensity(material->emissiveIntensity() * kEmissiveScale);
        }
        root()->addChild(pavilion);

// A metre around and above the pavilion so outside faces have probes in front, but not the
// ground.
        for (auto* render : pavilion->findComponents<RenderComponent>()) {
            for (auto* meshInstance : render->meshInstances()) {
                if (render->entity()->name() != "Ground") {
                    if (boxEmpty) {
                        pavilionBox = meshInstance->aabb();
                        boxEmpty = false;
                    } else {
                        pavilionBox.add(meshInstance->aabb());
                    }
                }
            }
            render->setBatchGroupId(kPavilionBatchGroup);
        }
        const Vector3 boxMin = pavilionBox.center() - pavilionBox.halfExtents() - Vector3(1.0f, 0.0f, 1.0f);
        const Vector3 boxMax = pavilionBox.center() + pavilionBox.halfExtents() + Vector3(1.0f, 1.0f, 1.0f);
        _volumeBox = BoundingBox((boxMin + boxMax) * 0.5f, (boxMax - boxMin) * 0.5f);
        engine()->batcher()->generate(scene().get(), {kPavilionBatchGroup});

        // The sun's shadow covers the pavilion for any camera, so it does not fade with distance.
        sunLight->setShadowBounds(_volumeBox);

        const Vector3 cameraPosition(-14.35f, 9.04f, 27.3f);
        Entity* camera = createCamera(cameraPosition);
        _cameraComp = camera->findComponent<CameraComponent>();
        _cameraComp->setLayers({LAYERID_WORLD, LAYERID_DYNAMIC, LAYERID_SKYBOX, LAYERID_IMMEDIATE, LAYERID_UI});
        _cameraComp->camera()->setFov(60.0f);
        _cameraComp->camera()->setNearClip(0.05f);
        _cameraComp->camera()->setFarClip(2000.0f);
        if (auto* controls = addOrbitControls(camera, Vector3(0.453f, -0.239f, -0.859f) * 25.0f + cameraPosition)) {
            controls->storeResetState();
        }

// The dynamic sky drives the sun light and the environment lighting the probes see when baked.
        _cameraComp->setToneMapping(TONEMAP_NEUTRAL);
        _sky = std::make_shared<DynamicSkyEffect>();
        _sky->setLight(sunLight);
        _sky->moonIntensity = 0.4f;
        _cameraComp->addFrameEffect(_sky);

        _path = {Vector3(-11.8f, 0.0f, -9.8f), Vector3(9.5f, 0.0f, -9.8f), Vector3(9.5f, 0.0f, 13.9f),
            Vector3(-11.8f, 0.0f, 13.9f), Vector3(-11.8f, 0.0f, -9.8f)};
        _pathDistances = {0.0f};
        for (size_t i = 1; i < _path.size(); ++i) {
            _pathDistances.push_back(_pathDistances.back() + (_path[i] - _path[i - 1]).length());
        }
        const float pathLength = _pathDistances.back();
        _dynamic = new Entity();
        _dynamic->setName("Dynamic");
        _dynamic->setEngine(engine());
        root()->addChild(_dynamic);
        for (int index = 0; index < 4; ++index) {
            Entity* entity = bitmojiContainer->instantiateRenderEntity();
            entity->setEngine(engine());
            for (auto* render : entity->findComponents<RenderComponent>()) {
                render->setCastShadows(true);
                render->setLayers({LAYERID_DYNAMIC});
                for (auto* meshInstance : render->meshInstances()) {
                    if (auto* material = dynamic_cast<StandardMaterial*>(meshInstance->material())) {
                        material->setMetalness(0.0f);
                        _probeLitMaterials.insert(material);
                    }
                }
            }
            auto* anim = static_cast<AnimComponent*>(entity->addComponent<AnimComponent>());
            anim->setActivate(true);
            anim->assignAnimation("Walk", walk);
            _dynamic->addChild(entity);
            _characters.push_back({entity, static_cast<float>(index) * pathLength / 4.0f});
        }

        _probeMaterial = std::make_shared<StandardMaterial>();
        _probeMaterial->setUseLighting(false);
        _probeMaterial->setUseSkybox(false);
        _probeMaterial->setUseMetalness(true);
        _probeMaterial->setMetalness(0.0f);
        _probeMaterial->setGloss(0.0f);
        _probeMaterial->setProbeVolumeDebug(true);
        _invalidProbeMaterial = std::make_shared<StandardMaterial>();
        _invalidProbeMaterial->setUseLighting(false);
        _invalidProbeMaterial->setUseSkybox(false);
        _invalidProbeMaterial->setDiffuse(Color(0.0f, 0.0f, 0.0f, 1.0f));
        _invalidProbeMaterial->setEmissive(Color(1.0f, 0.1f, 0.1f, 1.0f));
        _probeSpheres = new Entity();
        _probeSpheres->setName("ProbeSpheres");
        _probeSpheres->setEngine(engine());
        root()->addChild(_probeSpheres);
        for (StandardMaterial* material : {_probeMaterial.get(), _invalidProbeMaterial.get()}) {
            Entity* sphere = createPrimitive("sphere", material, Vector3(0.0f, 0.0f, 0.0f), Vector3(1.0f, 1.0f, 1.0f),
                {LAYERID_DYNAMIC});
            sphere->findComponent<RenderComponent>()->setCastShadows(false);
            _probeSpheres->addChild(root()->removeChild(sphere));
            _probeSphereEntities.push_back(sphere);
        }
        _probeSpheres->setEnabled(false);

        applyLighting(kPresets[_preset]);

        const char* bake = std::getenv("VISUTWIN_PROBE_BAKE");
        const std::vector<uint8_t> bytes = readFile(assetPath("models/concrete-pavilion-probes.bin"));
        std::unique_ptr<ProbeVolume> loaded = bake && std::atoi(bake) != 0 ? nullptr
            : ProbeVolume::deserialize(device().get(), bytes, _format);
        if (loaded) {
            setVolume(std::move(loaded));
            _volume->setActiveLighting(static_cast<uint32_t>(_preset));
            spdlog::info("Probes: {} probes, {} presets loaded", _volume->probeCount(), _volume->lightingCount());
        } else {
            setVolume(std::make_unique<ProbeVolume>(device().get(), _volumeBox, resolutionFor(_volumeBox), _format));
            _bakeQueue = {0, 1, 2};
            _captureQueued = true;
        }

        if (const char* show = std::getenv("VISUTWIN_PROBE_SHOW"); show && std::atoi(show) != 0) {
            _showProbes = true;
            showProbeSpheres(true);
        }

        spdlog::info("Controls: 1/2/3 preset, P probes, H sharpening, L leak reduction, V visibility, "
                     "O reflection occlusion, F format, -/= normal bias, G show probes, C characters, "
                     "B bake preset, K capture and bake, S bake source");
        return true;
    }

    void destroy() override
    {
        _baker.reset();
        _volume.reset();
        _sky.reset();
    }

    void update(const float dt) override
    {
        const float pathLength = _pathDistances.back();
        for (auto& character : _characters) {
            character.distance += dt * kWalkSpeed;
            const float d = std::fmod(character.distance, pathLength);
            size_t i = 0;
            while (i < _path.size() - 2 && _pathDistances[i + 1] < d) {
                ++i;
            }
            const float t = (d - _pathDistances[i]) / (_pathDistances[i + 1] - _pathDistances[i]);
            const Vector3 position = _path[i] + (_path[i + 1] - _path[i]) * t;
            const Vector3 direction = _path[i + 1] - _path[i];
            character.entity->setPosition(position);
            character.entity->setRotation(Quaternion::fromEulerAngles(0.0f,
                std::atan2(direction.getX(), direction.getZ()) * 180.0f / 3.14159265358979f, 0.0f));
        }

        if (_probeSpheres->enabled() && !_probeLines.empty()) {
            for (size_t i = 0; i + 1 < _probeLines.size(); i += 2) {
                scene()->drawLine(_probeLines[i], _probeLines[i + 1], Color(1.0f, 0.9f, 0.1f, 1.0f), false);
            }
        }

        stepBake();
    }

    bool onEvent(const SDL_Event& event) override
    {
        if (event.type != SDL_EVENT_KEY_DOWN || !_volume) {
            return false;
        }
        switch (event.key.key) {
        case SDLK_1:
        case SDLK_2:
        case SDLK_3:
            _preset = static_cast<int>(event.key.key - SDLK_1);
            if (!baking()) {
                applyLighting(kPresets[_preset]);
            }
            if (static_cast<uint32_t>(_preset) < _volume->lightingCount()) {
                _volume->setActiveLighting(static_cast<uint32_t>(_preset));
            }
            _volume->setIntensity(kPresets[_preset].intensity);
            break;
        case SDLK_P: _probesEnabled = !_probesEnabled; _volume->setEnabled(_probesEnabled); break;
        case SDLK_H: _volume->setShSharpening(!_volume->shSharpening()); break;
        case SDLK_L: _volume->setLeakReduction(!_volume->leakReduction()); break;
        case SDLK_V: _volume->setVisibilityEnabled(!_volume->visibility()); break;
        case SDLK_O: _volume->setReflectionOcclusion(!_volume->reflectionOcclusion()); break;
        case SDLK_F:
            _format = _format == PixelFormat::PIXELFORMAT_RGBA16F ? PixelFormat::PIXELFORMAT_RGBA8
                                                                 : PixelFormat::PIXELFORMAT_RGBA16F;
            _volume->setFormat(_format);
            break;
        case SDLK_MINUS: _volume->setNormalBias(std::max(0.0f, _volume->normalBias() - 0.1f)); break;
        case SDLK_EQUALS: _volume->setNormalBias(_volume->normalBias() + 0.1f); break;
        case SDLK_G:
            _showProbes = !_showProbes;
            showProbeSpheres(_showProbes && !baking());
            break;
        case SDLK_C: _charactersEnabled = !_charactersEnabled; _dynamic->setEnabled(_charactersEnabled && !baking()); break;
        case SDLK_B: queueBake(false); break;
        case SDLK_K: queueBake(true); break;
        case SDLK_S:
            _source = _source == ProbeSource::GBuffer ? ProbeSource::Scene : ProbeSource::GBuffer;
            break;
        case SDLK_D: save("concrete-pavilion-probes.bin"); break;
        default:
            return false;
        }
        spdlog::info("preset {}, probes {}, sharpening {}, leak reduction {}, visibility {}, reflection occlusion {}, "
                     "format {}, normal bias {:.1f}, bake source {}", _preset, _probesEnabled ? "on" : "off",
            _volume->shSharpening() ? "on" : "off", _volume->leakReduction() ? "on" : "off",
            _volume->visibility() ? "on" : "off", _volume->reflectionOcclusion() ? "on" : "off",
            _format == PixelFormat::PIXELFORMAT_RGBA8 ? "rgba8" : "rgba16f", _volume->normalBias(),
            _source == ProbeSource::GBuffer ? "geometry" : "scene");
        return true;
    }

private:
    struct Character
    {
        Entity* entity;
        float distance;
    };

    static constexpr Preset kPresets[3] = {
        {60.0f, 35.0f, 2.0f, 1.0f, 1.0f, 0.0f},
        {6.0f, 250.0f, 2.0f, 1.0f, 1.0f, 0.015f},
        {-20.0f, 120.0f, 2.0f, 1.0f, 3.0f, 0.1f},
    };

    // The resolution of a volume over a box at the probe spacing of 2.
    static std::array<uint32_t, 3> resolutionFor(const BoundingBox& box)
    {
        const Vector3& half = box.halfExtents();
        const auto count = [](const float extent) {
            return static_cast<uint32_t>(std::max(1.0f, std::round(extent * 2.0f / 2.0f)));
        };
        return {count(half.getX()), count(half.getY()), count(half.getZ())};
    }

    // The real-time lighting of a preset: the dynamic sky's settings, and its bloom.
    void applyLighting(const Preset& preset)
    {
        _sky->elevation = preset.elevation;
        _sky->rotation = preset.rotation;
        _sky->sunIntensity = preset.sunIntensity;
        _sky->luminance = preset.luminance;
        auto rendering = _cameraComp->rendering();
        rendering.bloomIntensity = preset.bloom;
        _cameraComp->setRendering(rendering);
    }

    void setVolume(std::unique_ptr<ProbeVolume> volume)
    {
        _baker.reset();
        _volume = std::move(volume);
        _volume->setEnabled(_probesEnabled);
        _volume->setIntensity(kPresets[_preset].intensity);
        _volume->setBlendDistance(0.2f);
        _probeSpheresStale = true;
        for (StandardMaterial* material : _probeLitMaterials) {
            ProbeVolume::applyToMaterial(*material);
        }
        ProbeVolume::applyToMaterial(*_probeMaterial);
    }

    void updateProbeSpheres()
    {
        const Vector3 cell = _volume->cellSize();
        const float size = std::min({cell.getX(), cell.getY(), cell.getZ()}) * 0.2f;
        std::vector<Matrix4> matrices[2];
        _probeLines.clear();
        const auto& offsets = _volume->offsets();
        for (uint32_t i = 0; i < _volume->probeCount(); ++i) {
            const Vector3 position = _volume->probePosition(i);
            matrices[_volume->validity()[i] ? 0 : 1].push_back(
                Matrix4::trs(position, Quaternion(0.0f, 0.0f, 0.0f, 1.0f), Vector3(size)));
            if (!offsets.empty() && (offsets[i * 3] != 0.0f || offsets[i * 3 + 1] != 0.0f || offsets[i * 3 + 2] != 0.0f)) {
                _probeLines.push_back(position);
                _probeLines.push_back(position + Vector3(offsets[i * 3], offsets[i * 3 + 1], offsets[i * 3 + 2]));
            }
        }
        for (int index = 0; index < 2; ++index) {
            auto* render = _probeSphereEntities[index]->findComponent<RenderComponent>();
            MeshInstance* meshInstance = render->meshInstances()[0];
            const int count = static_cast<int>(matrices[index].size());
            if (count > 0) {
                VertexBufferOptions options;
                options.data.resize(matrices[index].size() * sizeof(Matrix4));
                std::memcpy(options.data.data(), matrices[index].data(), options.data.size());
                auto buffer = device()->createVertexBuffer(VertexFormat::defaultInstancingFormat(), count, options);
                meshInstance->setInstancing(buffer, count);
            }
            _probeSphereEntities[index]->setEnabled(count > 0);
        }
    }

    void showProbeSpheres(const bool show)
    {
        if (show && _probeSpheresStale) {
            updateProbeSpheres();
            _probeSpheresStale = false;
        }
        _probeSpheres->setEnabled(show);
    }

    bool baking() const { return _baker && _baker->baking(); }

    void save(const std::string& path) const
    {
        const std::vector<uint8_t> bytes = _volume->serialize();
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        spdlog::info("Probes: saved {} bytes to {}", bytes.size(), path);
    }

    // A bake of the preset shown, or with `capture`, a capture of the geometry and a bake of
    // every preset; one requested during a bake runs after it.
    void queueBake(const bool capture)
    {
        if (capture) {
            _captureQueued = true;
            _bakeQueue = {0, 1, 2};
        } else if (std::find(_bakeQueue.begin(), _bakeQueue.end(), _preset) == _bakeQueue.end()) {
            _bakeQueue.push_back(_preset);
        }
    }

// One step a frame; the sky follows the preset for a few frames before its bake starts.
    void stepBake()
    {
        if (_baker && _baker->baking()) {
            return;
        }
        if (!_captureQueued && _bakeQueue.empty()) {
            if (_bakeActive) {
                _bakeActive = false;
                applyLighting(kPresets[_preset]);
                if (static_cast<uint32_t>(_preset) < _volume->lightingCount()) {
                    _volume->setActiveLighting(static_cast<uint32_t>(_preset));
                }
                _dynamic->setEnabled(_charactersEnabled);
                _probeSpheresStale = true;
                showProbeSpheres(_showProbes);
                spdlog::info("Probes: baked");
                if (!_savePath.empty()) {
                    save(_savePath);
                }
            }
            return;
        }
        if (!ProbeVolumeBaker::isSupported(device().get())) {
            spdlog::warn("Probes: this device cannot bake");
            _captureQueued = false;
            _bakeQueue.clear();
            return;
        }
        if (!_baker) {
            ProbeVolumeBakerOptions options;
            options.emissive = true;
            options.layers = {LAYERID_WORLD, LAYERID_SKYBOX};
            _baker = std::make_unique<ProbeVolumeBaker>(engine(), _volume.get(), options);
        }
// Hidden during a bake: not part of the baked lighting, and must not cast shadows into it.
        _bakeActive = true;
        _dynamic->setEnabled(false);
        _probeSpheres->setEnabled(false);

        if (_captureQueued || !_baker->hasGeometry()) {
            _captureQueued = false;
            ProbeVolumeCaptureOptions options;
            options.onComplete = [](const ProbeVolumeGeometryResult& result) {
                spdlog::info("Probes: captured {} probes, {} invalid, {} moved", result.probeCount,
                    result.invalidProbes, result.movedProbes);
            };
            _baker->captureGeometry(options);
            return;
        }

        const int index = _bakeQueue.front();
        if (_settleFrames == 0) {
            applyLighting(kPresets[index]);
            _settleFrames = 4;
            return;
        }
        if (--_settleFrames > 0) {
            return;
        }
        _bakeQueue.erase(_bakeQueue.begin());
        ProbeVolumeBakeOptions options;
        options.source = _source;
        options.index = static_cast<uint32_t>(index);
        options.bounces = _bounces;
        _baker->bakeLighting(options);
    }

    std::unique_ptr<Asset> _pavilionAsset;
    std::unique_ptr<Asset> _bitmojiAsset;
    std::unique_ptr<Asset> _walkAsset;
    Entity* _sun = nullptr;
    CameraComponent* _cameraComp = nullptr;
    std::shared_ptr<DynamicSkyEffect> _sky;
    std::set<StandardMaterial*> _probeLitMaterials;
    BoundingBox _volumeBox;

    std::vector<Vector3> _path;
    std::vector<float> _pathDistances;
    Entity* _dynamic = nullptr;
    std::vector<Character> _characters;

    std::shared_ptr<StandardMaterial> _probeMaterial;
    std::shared_ptr<StandardMaterial> _invalidProbeMaterial;
    Entity* _probeSpheres = nullptr;
    std::vector<Entity*> _probeSphereEntities;
    std::vector<Vector3> _probeLines;
    bool _probeSpheresStale = true;

    std::unique_ptr<ProbeVolume> _volume;
    std::unique_ptr<ProbeVolumeBaker> _baker;
    PixelFormat _format = PixelFormat::PIXELFORMAT_RGBA16F;
    ProbeSource _source = ProbeSource::GBuffer;
    int _preset = 1;
    bool _probesEnabled = true;
    bool _charactersEnabled = true;
    bool _showProbes = false;
    bool _captureQueued = false;
    bool _bakeActive = false;
    std::vector<int> _bakeQueue;
    std::string _savePath;
    uint32_t _bounces = 2;
    int _settleFrames = 0;
};

VISUTWIN_EXAMPLE_MAIN(ProbeVolumeExample)

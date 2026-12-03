// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream graphics/sky.
//
// A marble statue lit only by the environment, inside a sky projected from an HDRI, with three
// presets (Street Dome, Street Infinite, Room) and the camera frame's colour enhance.
//
// Keys stand in for upstream's control panel:
//   1 / 2 / 3   Preset: Street Dome / Street Infinite / Room
//   T           Type: cycle Infinite, Box, Dome
//   - / =       Exposure -/+ 0.05, 0..3
//   [ / ]       Rotation -/+ 10 degrees, 0..360
//   Down / Up   Tripod Y -/+ 0.05, 0..1
//   C           Color Enhance on/off
//   Q / A       shadows +/- 0.25, -3..3
//   W / S       highlights +/- 0.25, -3..3
//   E / D       midtones +/- 0.1, -1..1
//   Y / H       vibrance +/- 0.1, -1..1
//   U / J       dehaze +/- 0.1, -1..1
// A preset resets type, scale, position, tripod, exposure and rotation, and keeps the colour
// enhance settings.
//
// HDRIs: "Wide Street 02" and "Small Empty Room 2" by Poly Haven, CC BY 4.0.
//
// DEVIATION: upstream's Scale and Position fields have no keys; the presets set them.
// DEVIATION: there is no HDR output here, so the scene takes upstream's SDR branch, ACES.
// DEVIATION: the camera renders directly until colour enhance changes the image, where upstream
// always renders through a camera frame; the two images agree.
//
#include <algorithm>
#include <array>
#include <memory>

#include "exampleApp.h"
#include "extras/script/cameraControls.h"
#include "framework/assets/asset.h"
#include "framework/handlers/containerResource.h"
#include "platform/input/inputConstants.h"
#include "platform/input/keyboard.h"
#include "scene/constants.h"
#include "scene/graphics/envLighting.h"

using namespace visutwin::canvas;

namespace
{
    enum class Hdri { Street = 0, Room = 1 };

    struct SkyPreset
    {
        const char* name;
        Hdri hdri;
        int type;
        Vector3 scale;
        Vector3 position;
        float tripodY;
        float exposure;
        float rotation;
    };

    const std::array<SkyPreset, 3> kPresets = {{
        {"Street Dome", Hdri::Street, SKYTYPE_DOME, Vector3(200.0f, 200.0f, 200.0f), Vector3(0.0f, 0.0f, 0.0f),
            0.05f, 0.7f, 0.0f},
        {"Street Infinite", Hdri::Street, SKYTYPE_INFINITE, Vector3(1.0f, 1.0f, 1.0f), Vector3(0.0f, 0.0f, 0.0f),
            0.0f, 0.7f, 0.0f},
        {"Room", Hdri::Room, SKYTYPE_BOX, Vector3(44.0f, 24.0f, 28.0f), Vector3(0.0f, 0.0f, 0.0f),
            0.6f, 0.7f, 50.0f},
    }};
}

class SkyExample final: public ExampleApp
{
public:
// Single-sampled, so the direct path matches the camera frame's.
    SkyExample(): ExampleApp({.antialias = false, .hdrDisplay = true}) {}

protected:
    bool create() override
    {
        _statueAsset = std::make_unique<Asset>("statue", AssetType::CONTAINER, assetPath("models/statue.glb"));
        _hdriAssets[0] = std::make_unique<Asset>("hdri", AssetType::TEXTURE, assetPath("hdri/wide-street.hdr"),
            AssetData{.mipmaps = false});
        _hdriAssets[1] = std::make_unique<Asset>("hdri", AssetType::TEXTURE, assetPath("hdri/empty-room.hdr"),
            AssetData{.mipmaps = false});
        auto* statue = _statueAsset->resourceAs<ContainerResource>();
        if (!statue || !_hdriAssets[0]->resourceAs<Texture>() || !_hdriAssets[1]->resourceAs<Texture>()) {
            spdlog::error("Failed to load the statue or the wide-street / empty-room HDRIs");
            return false;
        }

        _statue = statue->instantiateRenderEntity();
        _statue->setEngine(engine());
        root()->addChild(_statue);

        auto* camera = createCamera(Vector3(-4.0f, 5.0f, 22.0f));
        camera->lookAt(0.0f, 0.0f, 1.0f);
        _cameraComponent = camera->findComponent<CameraComponent>();
        if (!_cameraComponent || !_cameraComponent->camera()) {
            spdlog::error("Failed to create the camera");
            return false;
        }
        _cameraComponent->camera()->setFarClip(500.0f);
        _cameraComponent->camera()->setFov(60.0f);
        _cameraComponent->setToneMapping(device()->isHdr() ? TONEMAP_NONE : TONEMAP_ACES);

        if (auto* controls = addOrbitControls(camera, entityBounds(_statue).center())) {
            controls->setPitchRange(Vector2(-90.0f, 90.0f));
            controls->setZoomRange(Vector2(0.01f, 500.0f));
            controls->storeResetState();
        }

        applyPreset(0);
        applyColorEnhance();

        spdlog::info("Keys: 1/2/3 preset, T type, - = exposure, [ ] rotation, Down/Up tripod Y, "
            "C color enhance, Q/A W/S E/D Y/H U/J shadows/highlights/midtones/vibrance/dehaze");
        return true;
    }

    void update(float /*dt*/) override
    {
        handleKeys();
    }

    void destroy() override
    {
        // The scene borrows the skybox and the env atlas; it is torn down after this
        if (scene()) {
            scene()->setSkybox(nullptr);
            scene()->setEnvAtlas(nullptr);
        }
    }

private:
// Each HDRI is converted once and kept, so a preset switch never frees a texture a frame in
// flight may still sample.
    void applyHdri(const Hdri hdri)
    {
        const auto index = static_cast<size_t>(hdri);
        if (!_skyboxes[index]) {
            Texture* source = _hdriAssets[index]->resourceAs<Texture>();

            _skyboxes[index].reset(EnvLighting::generateSkyboxCubemap(device().get(), source));

            _envAtlases[index].reset(EnvLighting::generateAtlas(device().get(), source));
        }
        scene()->setSkybox(_skyboxes[index].get());
        scene()->setEnvAtlas(_envAtlases[index].get());
    }

    void applyPreset(const size_t index)
    {
        const SkyPreset& preset = kPresets[index];
        applyHdri(preset.hdri);
        _type = preset.type;
        _scale = preset.scale;
        _position = preset.position;
        _tripodY = preset.tripodY;
        _exposure = preset.exposure;
        _rotation = preset.rotation;
        applySky();
        spdlog::info("Preset: {}", preset.name);
    }

    void applySky()
    {
        scene()->setSkyType(_type);
        scene()->sky()->node()->setLocalScale(_scale);
        scene()->sky()->node()->setLocalPosition(_position);
        scene()->sky()->setCenter(Vector3(0.0f, _tripodY, 0.0f));
        scene()->setSkyboxRotation(Quaternion::fromEulerAngles(0.0f, _rotation, 0.0f));
        scene()->setExposure(_exposure);
    }

    void applyColorEnhance()
    {
        auto rendering = _cameraComponent->rendering();
        rendering.colorEnhanceShadows = _enhance ? _shadows : 0.0f;
        rendering.colorEnhanceHighlights = _enhance ? _highlights : 0.0f;
        rendering.colorEnhanceMidtones = _enhance ? _midtones : 0.0f;
        rendering.colorEnhanceVibrance = _enhance ? _vibrance : 0.0f;
        rendering.colorEnhanceDehaze = _enhance ? _dehaze : 0.0f;
        _cameraComponent->setRendering(rendering);
    }

    static void step(float& value, const float delta, const float low, const float high)
    {
        value = std::clamp(value + delta, low, high);
    }

    void handleKeys()
    {
        const auto* keyboard = engine()->keyboard();
        if (!keyboard) {
            return;
        }

        // Preset
        if (keyboard->wasPressed(Key::Digit1)) {
            applyPreset(0);
        } else if (keyboard->wasPressed(Key::Digit2)) {
            applyPreset(1);
        } else if (keyboard->wasPressed(Key::Digit3)) {
            applyPreset(2);
        }

        // Individual sky settings
        bool skyChanged = true;
        if (keyboard->wasPressed(Key::T)) {
            _type = _type == SKYTYPE_INFINITE ? SKYTYPE_BOX : (_type == SKYTYPE_BOX ? SKYTYPE_DOME : SKYTYPE_INFINITE);
        } else if (keyboard->wasPressed(Key::Minus)) {
            step(_exposure, -0.05f, 0.0f, 3.0f);
        } else if (keyboard->wasPressed(Key::Equals)) {
            step(_exposure, 0.05f, 0.0f, 3.0f);
        } else if (keyboard->wasPressed(Key::LeftBracket)) {
            step(_rotation, -10.0f, 0.0f, 360.0f);
        } else if (keyboard->wasPressed(Key::RightBracket)) {
            step(_rotation, 10.0f, 0.0f, 360.0f);
        } else if (keyboard->wasPressed(Key::Down)) {
            step(_tripodY, -0.05f, 0.0f, 1.0f);
        } else if (keyboard->wasPressed(Key::Up)) {
            step(_tripodY, 0.05f, 0.0f, 1.0f);
        } else {
            skyChanged = false;
        }
        if (skyChanged) {
            applySky();
            spdlog::info("Sky: type {} exposure {:.2f} rotation {:.0f} tripod Y {:.2f}",
                _type == SKYTYPE_INFINITE ? "infinite" : (_type == SKYTYPE_BOX ? "box" : "dome"),
                _exposure, _rotation, _tripodY);
        }

        // ColorEnhance
        bool enhanceChanged = true;
        if (keyboard->wasPressed(Key::C)) {
            _enhance = !_enhance;
        } else if (keyboard->wasPressed(Key::Q)) {
            step(_shadows, 0.25f, -3.0f, 3.0f);
        } else if (keyboard->wasPressed(Key::A)) {
            step(_shadows, -0.25f, -3.0f, 3.0f);
        } else if (keyboard->wasPressed(Key::W)) {
            step(_highlights, 0.25f, -3.0f, 3.0f);
        } else if (keyboard->wasPressed(Key::S)) {
            step(_highlights, -0.25f, -3.0f, 3.0f);
        } else if (keyboard->wasPressed(Key::E)) {
            step(_midtones, 0.1f, -1.0f, 1.0f);
        } else if (keyboard->wasPressed(Key::D)) {
            step(_midtones, -0.1f, -1.0f, 1.0f);
        } else if (keyboard->wasPressed(Key::Y)) {
            step(_vibrance, 0.1f, -1.0f, 1.0f);
        } else if (keyboard->wasPressed(Key::H)) {
            step(_vibrance, -0.1f, -1.0f, 1.0f);
        } else if (keyboard->wasPressed(Key::U)) {
            step(_dehaze, 0.1f, -1.0f, 1.0f);
        } else if (keyboard->wasPressed(Key::J)) {
            step(_dehaze, -0.1f, -1.0f, 1.0f);
        } else {
            enhanceChanged = false;
        }
        if (enhanceChanged) {
            applyColorEnhance();
            spdlog::info("Color enhance {}: shadows {:.2f} highlights {:.2f} midtones {:.2f} vibrance {:.2f} "
                "dehaze {:.2f}", _enhance ? "on" : "off", _shadows, _highlights, _midtones, _vibrance, _dehaze);
        }
    }

    std::unique_ptr<Asset> _statueAsset;
    std::array<std::unique_ptr<Asset>, 2> _hdriAssets;
    std::array<std::unique_ptr<Texture>, 2> _skyboxes;
    std::array<std::unique_ptr<Texture>, 2> _envAtlases;

    Entity* _statue = nullptr;
    CameraComponent* _cameraComponent = nullptr;

    int _type = SKYTYPE_DOME;
    Vector3 _scale = Vector3(1.0f, 1.0f, 1.0f);
    Vector3 _position = Vector3(0.0f, 0.0f, 0.0f);
    float _tripodY = 0.0f;
    float _exposure = 0.7f;
    float _rotation = 0.0f;

    bool _enhance = false;
    float _shadows = 0.0f;
    float _highlights = 0.0f;
    float _midtones = 0.0f;
    float _vibrance = 0.0f;
    float _dehaze = 0.0f;
};

VISUTWIN_EXAMPLE_MAIN(SkyExample)

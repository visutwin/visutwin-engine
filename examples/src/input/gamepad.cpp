// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream input/gamepad.
//
// The statue under the helipad environment; the first pad's D-pad turns it.
//
// D-pad left / right (held)  rotate the statue about Y.
// D-pad up / down (pressed)  tilt the statue about X.
//
// DEVIATION: the statue reads the engine's GamePads, which the engine updates each frame, so
// the example calls no update(); buttons are named by SDL's layout, not standard-mapping indices.
//
#include <memory>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "platform/input/gamePads.h"
#include "scene/constants.h"

using namespace visutwin::canvas;

namespace
{
    constexpr size_t kPad1 = 0;
}

class GamepadExample final: public ExampleApp
{
public:
    GamepadExample(): ExampleApp({}) {}

protected:
    bool create() override
    {
        _helipad = std::make_unique<Asset>(
            "helipad-env-atlas",
            AssetType::TEXTURE,
            assetPath("cubemaps/helipad-env-atlas.png"),
            AssetData{
                .type = TextureType::TEXTURETYPE_RGBP,
                .mipmaps = false
            }
        );
        _statue = std::make_unique<Asset>(
            "statue", AssetType::CONTAINER, assetPath("models/statue.glb"));

        Texture* helipadTexture = _helipad->resourceAs<Texture>();
        ContainerResource* statueContainer = _statue->resourceAs<ContainerResource>();
        if (!helipadTexture || !statueContainer) {
            spdlog::error("Failed to load the helipad environment atlas or the statue");
            return false;
        }

        scene()->setEnvAtlas(helipadTexture);
        scene()->setExposure(1.6f);
        scene()->setSkyboxMip(1);

        auto* camera = createCamera(Vector3(0.0f, 7.0f, 25.0f));
        if (auto* component = camera->findComponent<CameraComponent>(); component && component->camera()) {
            component->camera()->setClearColor(Color(0.4f, 0.45f, 0.5f, 1.0f));
            component->setToneMapping(TONEMAP_ACES);
        }

        _entity = statueContainer->instantiateRenderEntity();
        root()->addChild(_entity);

        spdlog::info("D-pad left / right rotates the statue, up / down tilts it");
        return true;
    }

    void update(float) override
    {
        const auto* gamepads = engine()->gamepads();
        if (!gamepads || !_entity) {
            return;
        }
        if (gamepads->isPressed(kPad1, PadButton::DPadLeft)) {
            _entity->rotate(0.0f, -1.0f, 0.0f);
        }
        if (gamepads->isPressed(kPad1, PadButton::DPadRight)) {
            _entity->rotate(0.0f, 1.0f, 0.0f);
        }
        if (gamepads->wasPressed(kPad1, PadButton::DPadUp)) {
            _entity->rotate(-1.0f, 0.0f, 0.0f);
        }
        if (gamepads->wasPressed(kPad1, PadButton::DPadDown)) {
            _entity->rotate(1.0f, 0.0f, 0.0f);
        }
    }

private:
    std::unique_ptr<Asset> _helipad;
    std::unique_ptr<Asset> _statue;
    Entity* _entity = nullptr;
};

VISUTWIN_EXAMPLE_MAIN(GamepadExample)

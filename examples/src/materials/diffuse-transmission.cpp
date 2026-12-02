// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.10.2026
//
// Port of upstream materials/diffuse-transmission.
//
// Khronos' DiffuseTransmissionTest (Eric Chadwick / Darmstadt Graphics Group GmbH, CC BY 4.0,
// assets/models/DiffuseTransmissionTest.txt): thin squares lit from behind by the model's own
// light, the columns raising the transmitted fraction from 0 to 1.
//
#include <memory>

#include "exampleApp.h"
#include "extras/script/cameraControls.h"
#include "framework/assets/asset.h"
#include "framework/components/light/lightComponent.h"
#include "scene/constants.h"

using namespace visutwin::canvas;

class DiffuseTransmissionExample final : public ExampleApp
{
public:
    DiffuseTransmissionExample() : ExampleApp({}) {}

protected:
    bool create() override
    {
        _envAtlasAsset = std::make_unique<Asset>("env-atlas", AssetType::TEXTURE,
            assetPath("cubemaps/table-mountain-env-atlas.png"),
            AssetData{.type = TextureType::TEXTURETYPE_RGBP, .mipmaps = false});
        _modelAsset = std::make_unique<Asset>("model", AssetType::CONTAINER,
            assetPath("models/DiffuseTransmissionTest.glb"));

        if (Texture* envAtlas = _envAtlasAsset->resourceAs<Texture>()) {
            scene()->setEnvAtlas(envAtlas);
        }
        scene()->setSkyboxMip(1);

        auto* container = _modelAsset->resourceAs<ContainerResource>();
        if (!container) {
            spdlog::error("Diffuse Transmission needs models/DiffuseTransmissionTest.glb");
            return false;
        }
        // A glb's lights are imported disabled.
        Entity* model = container->instantiateRenderEntity();
        for (auto* light : model->findComponents<LightComponent>()) {
            light->setEnabled(true);
        }
        root()->addChild(model);

        Entity* camera = createCamera(Vector3(1.18f, -1.57f, 9.47f));
        auto* cameraComponent = camera->findComponent<CameraComponent>();
        if (!cameraComponent || !cameraComponent->camera()) {
            return false;
        }
        cameraComponent->camera()->setClearColor(Color(0.1f, 0.1f, 0.1f, 1.0f));
        cameraComponent->setToneMapping(TONEMAP_NEUTRAL);
        if (auto* controls = addOrbitControls(camera, Vector3(1.18f, -1.57f, -0.25f))) {
            controls->setPitchRange(Vector2(-90.0f, 90.0f));
            controls->storeResetState();
        }
        return true;
    }

private:
    std::unique_ptr<Asset> _envAtlasAsset;
    std::unique_ptr<Asset> _modelAsset;
};

VISUTWIN_EXAMPLE_MAIN(DiffuseTransmissionExample)

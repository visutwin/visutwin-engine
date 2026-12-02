// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 23.09.2026
//
// Port of upstream test/lightmap-sources (a hidden test example).
//
// The two sources of a lightmap, each group a box above its own ground plane:
//   1. "mesh instance": both meshes share ONE plain material and are baked; each result is
//      stored on its mesh instance, so the plane must not show the box's bake;
//   2. "material": a material with a lightmap assigned (clouds.jpg), not baked;
//   3. "both": that material, baked as well: the mesh instance lightmap wins (no clouds).
//
// DEVIATIONS:
// - The bake is the GpuLightmapper, its options carrying upstream's scene.lightmap* and
//   ambientBake* values.
// - Upstream's shadowBias 0.2 is in its own units; the authoring value here is 0.05.
// - Labels are text elements scaled into world units (setFontSize takes an int).
//
#include <memory>
#include <string>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "framework/components/element/elementComponent.h"
#include "framework/components/element/elementComponentSystem.h"
#include "framework/components/light/lightComponent.h"
#include "framework/components/render/renderComponent.h"
#include "framework/input/elementInput.h"
#include "framework/lightmapper/gpuLightmapper.h"
#include "platform/graphics/texture.h"
#include "scene/constants.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"

using namespace visutwin::canvas;

class LightmapSourcesExample final : public ExampleApp
{
public:
    LightmapSourcesExample()
        : ExampleApp({}) {}

protected:
    void configure(AppOptions& options) override
    {
        registerUi(options, {.screen = false});
    }

    bool create() override
    {
        _lightmapAsset = std::make_unique<Asset>("lightmap", AssetType::TEXTURE,
            assetPath("textures/clouds.jpg"));
        Texture* assignedLightmap = _lightmapAsset->resourceAs<Texture>();
        if (!assignedLightmap) {
            spdlog::error("Failed to load clouds.jpg");
            return false;
        }
        _font = std::make_unique<Asset>("label-font", AssetType::FONT, assetPath("fonts/roboto-regular.json"));

        // A lightmap carries the ambient already, so none of the groups adds it at runtime.
        scene()->setAmbientLight(0.16f, 0.18f, 0.24f);

        // The material of the meshes that take their lightmap from the mesh instance.
        _plain = std::make_shared<StandardMaterial>();
        _plain->setDiffuse(Color(0.8f, 0.8f, 0.8f));
        _plain->setGloss(0.3f);

        // The same material with a lightmap assigned, as a glb would; it samples uv1.
        _withLightmap = std::make_shared<StandardMaterial>();
        _withLightmap->setDiffuse(Color(0.8f, 0.8f, 0.8f));
        _withLightmap->setGloss(0.3f);
        _withLightmap->setLightMap(assignedLightmap);

        createGroup("mesh instance\n(runtime bake)", -3.6f, _plain.get(), true);
        createGroup("material\n(assigned texture)", 0.0f, _withLightmap.get(), false);
        createGroup("both\n(instance wins)", 3.6f, _withLightmap.get(), true);

        // A baked light: it affects lightmapped objects only (MASK_BAKE), and its area
        // spreads the shadow it bakes.
        auto* lightEntity = new Entity();
        lightEntity->setName("baked light");
        lightEntity->setEngine(engine());
        root()->addChild(lightEntity);
        lightEntity->setLocalEulerAngles(50.0f, -62.0f, 0.0f);
        auto* light = static_cast<LightComponent*>(lightEntity->addComponent<LightComponent>());
        light->setType(LightType::LIGHTTYPE_DIRECTIONAL);
        light->setColor(Color(1.0f, 0.8f, 0.55f));
        light->setIntensity(1.8f);
        light->setCastShadows(true);
        light->setShadowBias(0.05f);
        light->setShadowNormalBias(0.05f);
        light->setShadowDistance(50.0f);
        light->setShadowResolution(1024);
        light->setShadowType(SHADOW_PCF3_32F);
        light->setMask(MASK_BAKE);

        auto* camera = createCamera(Vector3(0.0f, 4.6f, 11.0f));
        if (auto* cameraComponent = camera->findComponent<CameraComponent>();
            cameraComponent && cameraComponent->camera()) {
            cameraComponent->camera()->setClearColor(Color(0.05f, 0.06f, 0.08f, 1.0f));
        }
        camera->lookAt(Vector3(0.0f, 0.7f, 0.0f));

        // Bake once the scene is complete.
        GpuLightmapper::Options options;
        options.lightmapSizeMultiplier = 256.0f;    // scene.lightmapSizeMultiplier
        options.lightmapMaxResolution = 2048;       // scene.lightmapMaxResolution
        options.lightmapFilterEnabled = true;       // scene.lightmapFilter*
        options.lightmapFilterRange = 5.0f;
        options.lightmapFilterSmoothness = 0.1f;
        options.directionalBakeNumSamples = 24;     // light.bakeNumSamples
        options.directionalBakeArea = 25.0f;        // light.bakeArea
        options.ambientBake = true;                 // scene.ambientBake
        options.ambientBakeNumSamples = 20;
        options.ambientBakeSpherePart = 0.4f;
        options.ambientBakeOcclusionBrightness = -0.3f;
        options.ambientBakeOcclusionContrast = -0.4f;
        options.bakeCameraTarget = Vector3(0.0f, 0.7f, 0.0f);
        options.bakeCameraDistance = 20.0f;
        _baker = std::make_unique<GpuLightmapper>(engine());
        _baker->bake(_bakeTargets, options);
        return true;
    }

    void postRender() override
    {
        if (_baker && _baker->baking() && _baker->update()) {
            spdlog::info("Lightmap sources: baked {} mesh instance(s)", _bakeTargets.size());
        }
    }

    void destroy() override
    {
        _baker.reset();
    }

private:
    // A box above its own ground plane, both with `material`.
    // DEVIATION: placed at x directly, where upstream parents them to a group root.
    void createGroup(const std::string& label, const float x, Material* material, const bool lightmapped)
    {
        const auto addMesh = [&](const char* type, const Vector3& position, const Vector3& scale,
                                 const bool castsIntoBake) {
            auto* entity = createPrimitive(type, material, position + Vector3(x, 0.0f, 0.0f), scale);
            auto* render = entity->findComponent<RenderComponent>();
            if (!render) {
                return;
            }
            // There is no realtime light here, so casting is only ever into the bake.
            render->setCastShadows(castsIntoBake);
            if (lightmapped) {
                for (auto* meshInstance : render->meshInstances()) {
                    _bakeTargets.push_back(meshInstance);
                }
            }
        };
        addMesh("plane", Vector3(0.0f, 0.0f, 0.0f), Vector3(3.2f, 1.0f, 3.2f), false);
        addMesh("box", Vector3(0.0f, 1.25f, 0.0f), Vector3(1.1f, 1.1f, 1.1f), lightmapped);

        createLabel(label, Vector3(x, 2.45f, 0.0f));
    }

    void createLabel(const std::string& message, const Vector3& position)
    {
        constexpr int kFontSize = 64;
        constexpr float kFontSizeWorld = 0.16f;
        const float scale = kFontSizeWorld / static_cast<float>(kFontSize);

        FontResource* fontResource = _font->resourceAs<FontResource>();
        if (!fontResource) {
            spdlog::warn("roboto-regular.json failed to load; the labels will be missing");
            return;
        }

        auto* text = new Entity();
        text->setEngine(engine());
        if (auto* element = static_cast<ElementComponent*>(text->addComponent<ElementComponent>())) {
            element->setType(ElementType::Text);
            element->setAnchor(Vector4(0.5f, 0.5f, 0.5f, 0.5f));
            element->setPivot(Vector2(0.5f, 0.5f));
            element->setFontResource(fontResource);
            element->setFontSize(kFontSize);
            element->setWidth(static_cast<float>(kFontSize) * 12.0f);
            element->setHeight(static_cast<float>(kFontSize) * 2.0f);
            element->setHorizontalAlign(ElementHorizontalAlign::Center);
            element->setText(message);
        }
        text->setLocalPosition(position);
        text->setLocalScale(scale, scale, scale);
        root()->addChild(text);
    }

    std::unique_ptr<Asset> _lightmapAsset;
    std::unique_ptr<Asset> _font;
    std::shared_ptr<StandardMaterial> _plain;
    std::shared_ptr<StandardMaterial> _withLightmap;
    std::vector<MeshInstance*> _bakeTargets;
    std::unique_ptr<GpuLightmapper> _baker;
};

VISUTWIN_EXAMPLE_MAIN(LightmapSourcesExample)

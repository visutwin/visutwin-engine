// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// Port of upstream particles/random-sprites.
//
// Two particle systems, each picking a random animation from its sprite sheet per particle; the
// full sheets are shown on a screen-space screen for reference.
//
#include <memory>
#include <vector>

#include "exampleApp.h"
#include "uiElements.h"
#include "core/math/curve.h"
#include "core/math/vector2.h"
#include "core/math/vector4.h"
#include "framework/assets/asset.h"
#include "framework/components/element/elementComponent.h"
#include "framework/components/element/elementComponentSystem.h"
#include "framework/components/particlesystem/particleSystemComponent.h"
#include "framework/components/particlesystem/particleSystemComponentSystem.h"
#include "framework/components/screen/screenComponent.h"
#include "scene/constants.h"

using namespace visutwin::canvas;

class ParticlesRandomSpritesExample final: public ExampleApp
{
public:
    ParticlesRandomSpritesExample(): ExampleApp({}) {}

protected:
    void configure(AppOptions& options) override
    {
        options.registerComponentSystem<ParticleSystemComponentSystem>();
        registerUi(options);
    }

    bool create() override
    {
        _coinsAsset = std::make_unique<Asset>("particlesCoinsTexture", AssetType::TEXTURE,
            assetPath("textures/particles-coins.png"));
        _bonusAsset = std::make_unique<Asset>("particlesBonusTexture", AssetType::TEXTURE,
            assetPath("textures/particles-bonus.png"));
        Texture* coins = _coinsAsset->resourceAs<Texture>();
        Texture* bonus = _bonusAsset->resourceAs<Texture>();
        if (!coins || !bonus) {
            spdlog::error("particles/random-sprites needs textures/particles-coins.png and particles-bonus.png");
            return false;
        }

        auto* camera = createCamera(Vector3(0.0f, 0.0f, 20.0f));
        if (auto* component = camera->findComponent<CameraComponent>(); component && component->camera()) {
            component->camera()->setClearColor(Color(0.23f, 0.5f, 0.75f, 1.0f));
        }

        createDirectionalLight(Vector3(45.0f, 0.0f, 0.0f), Color(1.0f, 1.0f, 1.0f, 1.0f), 1.0f);

        ScreenComponent* screen = createScreen();
        Entity* screenEntity = screen->entity();

        createEmitter(Vector3(-3.0f, 3.0f, 0.0f), coins, 4, 6, 4, 6);
        createEmitter(Vector3(3.0f, 3.0f, 0.0f), bonus, 4, 2, 7, 1);

        const Vector4 centre(0.5f, 0.5f, 0.5f, 0.5f);
        createElement(engine(), screenEntity, {.type = ElementType::Image, .texture = coins, .anchor = centre,
            .pivot = Vector2(1.75f, 1.0f), .width = 150.0f, .height = 225.0f});

        createElement(engine(), screenEntity, {.type = ElementType::Image, .texture = bonus, .anchor = centre,
            .pivot = Vector2(-0.5f, 1.0f), .width = 200.0f, .height = 100.0f});

        return true;
    }

private:
    // A particle system at `position` playing random animations of `sheet`
    void createEmitter(const Vector3& position, Texture* sheet, const int tilesX, const int tilesY,
        const int numAnimations, const int numFrames)
    {
        auto* entity = new Entity();
        entity->setEngine(engine());
        root()->addChild(entity);
        entity->setLocalPosition(position);

        auto* particles = static_cast<ParticleSystemComponent*>(entity->addComponent<ParticleSystemComponent>());
        if (!particles) {
            return;
        }
        auto& o = particles->options();
        o.numParticles = 32;
        o.lifetime = 2.0f;
        o.lifetime2 = 2.0f;
        o.rate = 0.2f;
        o.colorMap = sheet;
        o.initialVelocity = 0.125f;
        o.emitterShape = ParticleEmitterShape::EMITTERSHAPE_SPHERE;
        o.emitterRadius = 2.0f;
        o.animTilesX = tilesX;
        o.animTilesY = tilesY;
        o.animSpeed = 4.0f;
        o.autoPlay = true;
        o.alphaGraph = Curve(std::vector<float>{0.0f, 0.0f, 0.5f, 1.0f, 1.0f, 0.0f});
        o.scaleGraph = Curve(std::vector<float>{0.0f, 0.1f, 1.0f, 0.5f});
        o.animNumAnimations = numAnimations;
        o.animNumFrames = numFrames;
        o.randomizeAnimIndex = true;

        particles->apply();
        particles->play();
    }

    std::unique_ptr<Asset> _coinsAsset;
    std::unique_ptr<Asset> _bonusAsset;
};

VISUTWIN_EXAMPLE_MAIN(ParticlesRandomSpritesExample)

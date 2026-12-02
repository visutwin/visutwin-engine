// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.07.2026
//
#pragma once

#include <memory>
#include <vector>

#include "framework/components/component.h"
#include "scene/particles/particleEmitter.h"

namespace visutwin::canvas
{
    /**
     * GPU particle system: mutate options(), then apply(). The component system steps the
     * simulation each engine update.
     */
    class ParticleSystemComponent : public Component
    {
    public:
        ParticleSystemComponent(IComponentSystem* system, Entity* entity);
        ~ParticleSystemComponent() override;

        void initializeComponentData() override {}
        void cloneFrom(const Component* source) override;


        ParticleEmitterOptions& options() { return _options; }
        const ParticleEmitterOptions& options() const { return _options; }

        /// Builds the emitter and attaches its mesh instance to the entity's RenderComponent.
        void apply();

        /// Unfreeze, show, and loop again if the options loop.
        void play();
        void pause();
        void resume();
        /// Stop emitting; live particles finish their lives.
        void stop();
        /// Restart from time zero, pre-warming if asked to.
        void reset();

        /// Assigned by a screen in its hierarchy (ScreenComponent::syncDrawOrder).
        [[nodiscard]] int drawOrder() const { return _drawOrder; }
        void setDrawOrder(int value);

        [[nodiscard]] bool playing() const { return _emitter && _emitter->playing(); }
        [[nodiscard]] const std::shared_ptr<ParticleEmitter>& emitter() const { return _emitter; }

        /// False when there was nothing to simulate (not counted in stats.particles).
        bool update(float dt);

    private:

        ParticleEmitterOptions _options;
        std::shared_ptr<ParticleEmitter> _emitter;
        MeshInstance* _meshInstance = nullptr;
        int _drawOrder = 0;
    };
}

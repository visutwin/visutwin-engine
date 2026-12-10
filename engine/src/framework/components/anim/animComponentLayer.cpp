// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#include "animComponentLayer.h"

#include <algorithm>

#include "animComponent.h"
#include "framework/anim/binder/defaultAnimBinder.h"
#include "framework/entity.h"

namespace visutwin::canvas
{
    AnimComponentLayer::AnimComponentLayer(std::string name, const size_t index, AnimComponent* component,
        const std::vector<AnimStateDesc>& states, const std::vector<AnimTransitionDesc>& transitions,
        const float weight, const AnimLayerBlendType blendType, std::unordered_set<std::string> mask,
        const bool activate)
        : _name(std::move(name)), _index(index), _weight(weight),
          _blendType(blendType), _mask(std::move(mask))
    {
        // The controller starts in START, and ANY / END take part in transition lookup.
        auto allStates = states;
        for (const auto& controlState : {ANIM_STATE_START, ANIM_STATE_ANY, ANIM_STATE_END}) {
            const bool present = std::any_of(allStates.begin(), allStates.end(),
                [&controlState](const AnimStateDesc& state) { return state.name == controlState; });
            if (!present) {
                allStates.push_back(AnimStateDesc{controlState});
            }
        }

        _evaluator = std::make_unique<AnimEvaluator>(
            std::make_unique<DefaultAnimBinder>(component ? component->entity() : nullptr));
        // To the component, which composes every layer.
        if (component) {
            _evaluator->setPoseSink([component, index](const size_t slot, const std::string& nodePath,
                    const AnimTransform& value) {
                component->accumulateLayerPose(index, slot, nodePath, value);
            });
        }
        _controller = std::make_unique<AnimController>(
            _evaluator.get(), allStates, transitions, activate, component,
            [component](const std::string& parameterName) -> AnimParameter* {
                return component ? component->findParameter(parameterName) : nullptr;
            },
            [component](const std::string& parameterName) {
                if (component) {
                    component->consumeTrigger(parameterName);
                }
            });
        if (component && component->speed() < 0.0f) {
            _controller->setPlaybackDirection(-1);
        }
    }
}

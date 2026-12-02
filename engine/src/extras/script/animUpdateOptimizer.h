// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 15.11.2026
//
// Lowers an animated character's CPU cost by steering its anim component's offscreenUpdate and
// evaluationInterval. Add it to the entity carrying the AnimComponent.
//
// - Visibility prediction: the anim component judges visibility from the previous frame, so the
//   script tests the bounds (grown by `margin`) against the camera's frustum BEFORE the animation
//   update and sets FULL or `offscreenUpdate`.
// - Distance LOD: evaluated every frame within `lodDistance`, every other up to twice that, and so
//   on up to `maxEvaluationInterval`; 0 turns it off.
//
// Runs in update(), before the animation update; whatever moves the camera must run first, or
// `margin` must cover the movement. The bounds are the render components' custom AABB, or the
// mesh instances' (skinned: bone transforms every frame, warned once).
//
#pragma once

#include <vector>

#include "framework/components/anim/animComponent.h"
#include "framework/destroyWatch.h"
#include "framework/script/script.h"
#include "framework/script/scriptRegistry.h"

namespace visutwin::canvas
{
    class Entity;
    class RenderComponent;

    class AnimUpdateOptimizer : public Script
    {
    public:
        SCRIPT_NAME("AnimUpdateOptimizer")

        AnimUpdateOptimizer();
        ~AnimUpdateOptimizer() override;

        void initialize() override;
        void update(float dt) override;
        void cloneFrom(const Script& source) override;
        void resolveClonedReferences(const Script& source, const CloneNodeMap& map) override;

        /// The camera entity the character is optimised for.
        [[nodiscard]] Entity* camera() const { return _camera; }
        void setCamera(Entity* camera);

        /// Off, the anim component takes `offscreenUpdate` and judges visibility alone.
        [[nodiscard]] bool predict() const { return _predict; }
        void setPredict(const bool value) { _predict = value; }

        /// Grows the bounds, so a character just outside a moving view is predicted visible.
        [[nodiscard]] float margin() const { return _margin; }
        void setMargin(const float value) { _margin = value; }

        /// While the character is not predicted visible.
        [[nodiscard]] AnimOffscreenUpdate offscreenUpdate() const { return _offscreenUpdate; }
        void setOffscreenUpdate(const AnimOffscreenUpdate value) { _offscreenUpdate = value; }

        /// Distance per step of the evaluation interval; 0 evaluates every frame.
        [[nodiscard]] float lodDistance() const { return _lodDistance; }
        void setLodDistance(const float value) { _lodDistance = value; }

        /// For the character furthest from the camera.
        [[nodiscard]] int maxEvaluationInterval() const { return _maxEvaluationInterval; }
        void setMaxEvaluationInterval(const int value) { _maxEvaluationInterval = value < 1 ? 1 : value; }

        /// Predicted visible in the last update.
        [[nodiscard]] bool visible() const { return _visible; }

    private:
        bool predictVisible(Entity* cameraEntity);
        void restoreDefaults();

        Entity* _camera = nullptr;
        DestroyWatch _cameraWatch;
        bool _predict = true;
        float _margin = 1.0f;
        AnimOffscreenUpdate _offscreenUpdate = AnimOffscreenUpdate::STATE;
        float _lodDistance = 0.0f;
        int _maxEvaluationInterval = 4;
        bool _visible = false;

        std::vector<RenderComponent*> _renders;
        EventHandlePtr _renderAddHandle;
        EventHandlePtr _renderRemoveHandle;
    };
}

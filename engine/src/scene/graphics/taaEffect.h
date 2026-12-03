// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 15.10.2026
//
// Temporal anti-aliasing as a resolve-stage camera frame effect: a per-frame camera jitter
// accumulated into a depth-reprojected history (RenderPassTAA), which replaces the scene colour
// for everything after.
//
// DEVIATION: built in, owned by the camera (CameraComponent::taaEffect, configured by taa())
// rather than registered; its requirements are the frame's own, outside the effects' rebuild key.
// Its pass and history survive frame rebuilds while TAA stays on.
//
#pragma once

#include <memory>

#include "cameraFrameEffect.h"

namespace visutwin::canvas
{
    class RenderPassTAA;
    class RenderPassTemporalUpscale;

    class TaaEffect final : public CameraFrameEffect
    {
    public:
        explicit TaaEffect(CameraComponent* camera);
        ~TaaEffect() override;

        /// Enabled and the camera's TAA switched on.
        [[nodiscard]] bool active() const override;
        [[nodiscard]] bool ownsPasses() const override { return true; }
        [[nodiscard]] float cameraJitter() const override;

        void createPasses(const CameraFrameEffectResources& resources, CameraFrameEffectPasses& passes) override;
        void destroyPasses() override;
        void update() override;
        void resolveScene(CameraFrameEffectScene& scene) override;

        /// The exposure compose displays with (1 under NONE): the history is blended at it.
        void setDisplayExposure(float value);

        /// While the frame has one; null while the platform's scaler resolves.
        [[nodiscard]] const std::shared_ptr<RenderPassTAA>& pass() const { return _pass; }
        /// While the platform's scaler resolves (TaaSettings::platformScaler).
        [[nodiscard]] const std::shared_ptr<RenderPassTemporalUpscale>& platformPass() const { return _platformPass; }

    private:
        CameraComponent* _camera = nullptr;
        std::shared_ptr<RenderPassTAA> _pass;
        std::shared_ptr<RenderPassTemporalUpscale> _platformPass;
        // The platform refused the scene's formats or scale; the engine's TAA resolves until the
        // setting is turned off and on.
        bool _platformRefused = false;
        float _displayExposure = 1.0f;
    };
}

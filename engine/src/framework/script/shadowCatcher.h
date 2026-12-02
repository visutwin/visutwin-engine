// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
// A script that creates a shadow-catching ground plane beneath the target entity: its
// shadow factor, blended multiplicatively, darkens only the shadowed background.
//
#pragma once

#include <memory>

#include "script.h"
#include "scriptRegistry.h"

namespace visutwin::canvas
{
    class Entity;
    class StandardMaterial;

    /**
     * Creates a child ground plane that renders only shadows (multiplicative blending,
     * VT_FEATURE_SHADOW_CATCHER, casting none itself).
     */
    class ShadowCatcher : public Script
    {
    public:
        SCRIPT_NAME("shadowCatcher")

        // --- Configuration (can be set before or after initialize) ---

        // Default 20x20.
        float planeScale() const { return _planeScale; }
        void setPlaneScale(float value);

        // Below the entity's position.
        float yOffset() const { return _yOffset; }
        void setYOffset(float value);

        // 0 no shadow, 1 full darkening.
        float intensity() const { return _intensity; }
        void setIntensity(float value) { _intensity = value; }

        void initialize() override;

    private:
        float _planeScale = 20.0f;
        float _yOffset = 0.0f;
        float _intensity = 1.0f;

        Entity* _planeEntity = nullptr;
        StandardMaterial* _material = nullptr;
    };
}

REGISTER_SCRIPT(visutwin::canvas::ShadowCatcher, "shadowCatcher")

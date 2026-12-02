// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2026
//
#pragma once

#include <vector>

namespace visutwin::canvas
{
    class Light;
    struct ShadowCasterBounds;

    /**
     * Classifies `light`'s casters into its six omni faces in ONE sweep (a few comparisons in
     * light space per caster), into each face's LightRenderData::visibleCasters stamped with
     * `frame` (renderVersion). REQUIRES the face order +X, -X, +Y, -Y, +Z, -Z
     * (`omniFaceAxisTests`). `casters` comes from collectLightIndependentShadowCasters. Does
     * nothing unless the light is a shadow-casting omni.
     */
    void cullShadowCastersOmni(Light* light, const std::vector<ShadowCasterBounds>& casters, int frame);
}

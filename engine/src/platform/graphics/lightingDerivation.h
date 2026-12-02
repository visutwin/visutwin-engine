// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.09.2026
//
// The lighting block's values, decided once for both backends (colour decodes, cookie and
// shadow slots, unused-slot defaults, omni near and relative bias, active directional slots);
// packLightingBlock lays them out. A value decided in one binder lets the backends drift.
//
#pragma once

#include <cstdint>
#include <vector>

#include "core/math/color.h"
#include "core/math/vector3.h"
#include "platform/graphics/graphicsDevice.h"
#include "scene/constants.h"

namespace visutwin::canvas
{
    struct DerivedLight
    {
        const GpuLightData* source = nullptr;   // the renderer's light, for fields copied as they are
        // From lightRadiance: pack these two, never the source's colour and intensity.
        float linearColor[3] = {0.0f, 0.0f, 0.0f};
        float intensity = 0.0f;
    };

    struct DerivedLocalShadow
    {
        bool active = false;
        bool isOmni = false;
        Texture* spotMap = nullptr;     // a spot light's 2D depth map (EVSM moments when vsm)
        bool vsm = false;               // spot VSM_16F: distance-ratio moments, not depth
        Texture* omniMap = nullptr;     // an omni light's depth cube
        float matrix[16] = {};          // spot: world -> shadow clip, column-major; else zeros
        // bias, normal bias, intensity, 1 for omni
        float params[4] = {0.0001f, 0.0f, 1.0f, 0.0f};
        // Omni: near, far, and the RELATIVE bias applied to the receiver distance before the
        // projection (a post-projection offset erases cube shadows).
        float omniNear = 0.0f;
        float omniFar = 0.0f;
        float omniBias = 0.0f;
        float pcss[4] = {0.0f, 0.0f, 0.0f, 0.0f};   // search area (0 = off), near, far, 1 = VSM
    };

    struct DerivedCookieSlot
    {
        Texture* texture = nullptr;
        float matrix[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        float params[4] = {1.0f, 1.0f, 0.0f, 0.0f};   // intensity, falloff, channel
        float transform[4] = {1.0f, 0.0f, 0.0f, 1.0f}; // 2D only: the cookie 2x2, mat2 columns
    };

    struct DerivedLighting
    {
        float ambient[4] = {};              // linear
        float ambientSH[9][4] = {};         // zeros when no probe
        float viewProjection[16] = {};      // identity when none is given

        uint32_t lightCount = 0;            // at most the backend's light capacity
        std::vector<DerivedLight> lights;

        float fogColorDensity[4] = {};      // linear colour, density
        float fogStartEndType[4] = {};      // start, end, FogType (0 when fog is off)
        SkyHazeData skyHaze;                // the sky of a FOG_DYNAMIC_SKY_HAZE fog

        bool directionalActive[ShadowParams::kMaxDirectionalShadows] = {};

        // The clustered-light mask bit the draw accepts (clusterParams2.y): MASK_AFFECT_DYNAMIC if
        // the draw's mask has it, else MASK_AFFECT_LIGHTMAPPED. Filtered in the shader, as
        // clustered lights share one grid per light set.
        uint32_t clusterLightAccept = MASK_AFFECT_DYNAMIC;

        static constexpr float kOmniShadowBias = 0.002f;
        DerivedLocalShadow localShadows[ShadowParams::kMaxLocalShadows];

        // Two 2D (spot) and two cube (omni) slots; cookieIndex picks within its type's pool.
        DerivedCookieSlot cookie2D[2];
        DerivedCookieSlot cookieCube[2];
    };

    /// The block's values for one layer. `meshLightMask` is the mask of the draws it serves.
    DerivedLighting deriveLighting(const Color& ambientColor, const std::vector<GpuLightData>& lights,
        size_t maxLights, const FogParams& fogParams, const ShadowParams& shadowParams,
        const Vector3* ambientSH, const Matrix4* viewProjection,
        uint32_t meshLightMask = MASK_AFFECT_DYNAMIC);
}

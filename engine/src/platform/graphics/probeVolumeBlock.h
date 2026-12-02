// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
// The probe volume's part of the lighting block, declared field for field as `ProbeVolumeData` in
// forward-fragment-head.slang. Filled by ProbeVolume, set per layer for its camera.
//
#pragma once

#include <cstdint>

namespace visutwin::canvas
{
    struct ProbeVolumeBlock
    {
        float boxMin[4] = {};           // xyz the box of the volume
        float boxMax[4] = {};
        float invSize[4] = {};          // xyz 1 / the size of the box, 0 along an axis of no extent
        float count[4] = {1.0f, 1.0f, 1.0f, 0.0f};   // xyz the probes along each axis
        float cellSize[4] = {};         // xyz the size of a cell
        // normal bias, intensity, SH sharpening weight, leak reduction weight
        float params[4] = {};
        // 1 / blend distance, probe weight (0: the environment's ambient), reflection occlusion
        float blend[4] = {};
        float encoding[4] = {};         // 1 for 8-bit texels, the scale of L0 of 8-bit texels
        // 1 to use visibility, tiles per atlas row, texels per map side
        float visibility[4] = {};
        float visibilityInvSize[4] = {1.0f, 1.0f, 0.0f, 0.0f};   // 1 / the size of the atlas
        // Bindless lanes of the probe texture, validity volume and visibility atlas (0: white).
        uint32_t lanes[4] = {};
        // During a bake, for its capture cameras: lanes of the geometry and sky atlases and the
        // capture positions, and the atlas sizes (VT_FEATURE_PROBE_LIGHTING).
        uint32_t bakeLanes[4] = {};
        uint32_t bakeSkyLane[4] = {};
        float bakeAtlas[4] = {};
    };
    static_assert(sizeof(ProbeVolumeBlock) == 224, "the forward program declares this size");
}

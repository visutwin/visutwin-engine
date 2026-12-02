// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// The uniform block of Scalable Ambient Obscurance (ssao.slang). Quad slot 0: scene depth.
//
#pragma once

#include <cstdint>

namespace visutwin::canvas::ssao_shaders
{
    /**
     * Matches SsaoUniforms in ssao.slang. Each float2 follows an explicit pad so it is 8-byte
     * aligned under both MSL and std140.
     */
    struct alignas(16) SsaoUniforms
    {
        float aspect = 1.0f;                      // offset  0
        float _pad0 = 0.0f;                       // offset  4
        float invResolution[2] = {0.0f, 0.0f};    // offset  8
        float sampleCount[2] = {12.0f, 1.0f};     // offset 16  x = count, y = 1/count
        float spiralTurns = 10.0f;                // offset 24
        float _pad1 = 0.0f;                       // offset 28
        float angleIncCosSin[2] = {0.0f, 0.0f};   // offset 32
        float maxLevel = 0.0f;                    // offset 40
        float invRadiusSquared = 0.0f;            // offset 44
        float minHorizonAngleSineSquared = 0.0f;  // offset 48
        float bias = 0.001f;                      // offset 52
        float peak2 = 0.0f;                       // offset 56
        float intensity = 0.0f;                   // offset 60
        float power = 6.0f;                       // offset 64
        float projectionScaleRadius = 0.0f;       // offset 68
        float randomize = 0.0f;                   // offset 72
        float cameraNear = 0.1f;                  // offset 76
        float cameraFar = 1000.0f;                // offset 80
    };
    static_assert(sizeof(SsaoUniforms) == 96);

}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.12.2025
//
#include "constants.h"

namespace visutwin::canvas
{
    const std::unordered_map<ShadowType, ShadowTypeInfo> shadowTypeInfo = {
        { SHADOW_PCF1_32F, { "PCF1_32F", "PCF1", PixelFormat::PIXELFORMAT_DEPTH, true, false }},
        { SHADOW_PCF3_32F, { "PCF3_32F", "PCF3", PixelFormat::PIXELFORMAT_DEPTH, true, false }},
        { SHADOW_PCF5_32F, { "PCF5_32F", "PCF5", PixelFormat::PIXELFORMAT_DEPTH, true, false }},
        { SHADOW_VSM_16F, { "VSM_16F", "VSM", PixelFormat::PIXELFORMAT_RGBA16F, false, true }},
        // DEVIATION: PCSS samples the plain depth map (upstream an R32F colour map), so it
        // renders the same depth-only map as PCF (pcf=true).
        { SHADOW_PCSS_32F, { "PCSS_32F", "PCSS", PixelFormat::PIXELFORMAT_DEPTH, true, false }},
    };
}
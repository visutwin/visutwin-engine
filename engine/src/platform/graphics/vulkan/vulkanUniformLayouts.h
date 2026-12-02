// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.06.2026
//
// GPU-side uniform block layouts for the Vulkan backend.
//
// They mirror the Slang forward program's std140 blocks without padding: every member is a vec4
// or four scalars. validateForwardLayout and slangBundleTests hold the sizes.
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <array>
#include <cstdint>

#include "platform/graphics/lightingBlock.h"
#include "platform/graphics/shaderBindings.h"

namespace visutwin::canvas
{
    // The binding constants come from the one table in shaderBindings.h.

    // The lighting block at set 2: the layout both backends share (lightingBlock.h).
    using VulkanGpuLight = GpuLightBlock;
    using VulkanLightingUBO = LightingBlock;
    using VulkanEnvEncoding = EnvAtlasEncoding;

    // Light type encoding stored in VulkanGpuLight::directionType[3].
    enum class VulkanLightTypeTag : uint32_t
    {
        Directional = 0u,
        Point = 1u,
        Spot = 2u,
    };
}

#endif // VISUTWIN_HAS_VULKAN

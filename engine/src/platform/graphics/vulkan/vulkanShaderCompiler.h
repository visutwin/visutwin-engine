// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.07.2026
//
// Runtime GLSL -> SPIR-V compilation for the Vulkan backend.
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace visutwin::canvas
{
    enum class VulkanShaderStage
    {
        Vertex,
        Fragment,
        Compute,
    };

    /// Whether runtime GLSL compilation is built in (VISUTWIN_HAS_SHADERC).
    bool vulkanShaderCompilerAvailable();

    /// GLSL to SPIR-V for custom shaders; empty on failure (logged) or without shaderc.
    std::vector<uint32_t> vulkanCompileGlsl(const std::string& source,
        VulkanShaderStage stage, const std::string& name,
        const std::vector<std::pair<std::string, std::string>>& defines = {});

    class ShaderDiskCache;
    /// The persistent cache vulkanCompileGlsl reads and writes, keyed on the stage, defines
    /// and source in full; null turns it off. Set and cleared by the device owning it.
    void setVulkanShaderDiskCache(const ShaderDiskCache* cache);
    /// Clears it if it is still `cache` (another device may have set its own since).
    void releaseVulkanShaderDiskCache(const ShaderDiskCache* cache);

}

#endif // VISUTWIN_HAS_VULKAN

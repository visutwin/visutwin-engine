// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
// The device-cached shader of a fullscreen pass or a bake, created from source on the first
// request. A shader that fails to compile is not cached, so the next request tries again.
//
#pragma once

#include <memory>
#include <string>
#include <utility>

#include "platform/graphics/graphicsDevice.h"

namespace visutwin::canvas
{
    class Shader;

    /// Creates and caches `cacheKey`; null (nothing cached) on failure.
    std::shared_ptr<Shader> createCachedQuadShader(GraphicsDevice* device, const char* cacheKey,
        const char* vertexEntry, const char* fragmentEntry, const std::string& source);

    /// The cached shader; `buildSource(bool glsl)` runs only on a miss.
    template <typename BuildSource>
    std::shared_ptr<Shader> getOrCreateQuadShader(GraphicsDevice* device, const char* cacheKey,
        const char* vertexEntry, const char* fragmentEntry, BuildSource&& buildSource)
    {
        if (!device) {
            return nullptr;
        }
        if (auto cached = device->getCachedShader(cacheKey)) {
            return cached;
        }
        const bool glsl = device->shaderLanguage() == ShaderLanguage::Glsl;
        return createCachedQuadShader(device, cacheKey, vertexEntry, fragmentEntry,
            std::forward<BuildSource>(buildSource)(glsl));
    }

    /// The cached shader from a fixed MSL and GLSL source.
    inline std::shared_ptr<Shader> getOrCreateQuadShader(GraphicsDevice* device, const char* cacheKey,
        const char* vertexEntry, const char* fragmentEntry, const char* msl, const char* glsl)
    {
        return getOrCreateQuadShader(device, cacheKey, vertexEntry, fragmentEntry,
            [&](const bool isGlsl) { return std::string(isGlsl ? glsl : msl); });
    }
}

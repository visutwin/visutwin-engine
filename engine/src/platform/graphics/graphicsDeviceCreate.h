// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2025
//
#pragma once

#include <vector>
#include <functional>
#include <string>
#include <memory>

#include "graphicsDevice.h"
#include "SDL3/SDL_video.h"

namespace visutwin::canvas
{
    enum class Backend
    {
        Metal,
        Vulkan,
        WebGPU
    };

    /// What the back buffer holds for the display.
    enum class DisplayFormat
    {
        /// 8-bit, gamma-encoded sRGB: always available.
        LDR,
        /// 16-bit float, gamma-encoded EXTENDED sRGB: values above 1 are brighter than SDR white,
        /// shown as such on a display with HDR headroom. On a display without it the device falls
        /// back to LDR (GraphicsDevice::isHdr says which).
        HDR
    };

    struct GraphicsDeviceOptions
    {
        Backend backend{ Backend::Metal };

        void* swapChain{nullptr};

        SDL_Window* window{nullptr};

        /// Sync presentation to the display refresh, for an even dt. Off only for uncapped
        /// benchmarking.
        bool vsync{true};

#ifdef VISUTWIN_DEBUG_GPU_VALIDATION
        bool enableValidation{true};
#else
        bool enableValidation{false};
#endif

        /// Keep compiled shaders on disk where the backend must (Vulkan); an empty directory is
        /// the per-user default (ShaderDiskCache::resolveDirectory).
        bool persistentShaderCache{true};
        std::string shaderCacheDirectory;
        /// Vulkan's pipeline cache file name, one per application; empty: the executable's name.
        std::string pipelineCacheName;

        /// Multisample the back buffer (kBackBufferSamples or the device maximum, fixed for the
        /// device's life). A scene with an antialiased target of its own or splats turns it off.
        bool antialias{true};

        /// The back buffer's format. Under HDR, tone mapping NONE keeps the scene's range rather
        /// than clipping it at SDR white.
        DisplayFormat displayFormat{DisplayFormat::LDR};

        /// Vulkan: extensions enabled beside the engine's where the driver has them, for an API
        /// sharing the device (XrBackend::configureGraphicsDevice fills them).
        std::vector<std::string> vulkanInstanceExtensions;
        std::vector<std::string> vulkanDeviceExtensions;

        /// Vulkan: asked once the instance exists for the physical device to use (a headset's
        /// GPU); null, or a null answer, leaves the choice to the engine.
        std::function<void*(void* vulkanInstance)> vulkanPhysicalDevice;
    };

    const char* backendName(Backend backend);

    /// The backend for an application with no preference: VISUTWIN_BACKEND when it names a
    /// compiled backend, else Vulkan when available, else Metal. Needed before the window is made.
    Backend defaultBackend();

    /// Appends " [Metal]" / " [Vulkan]" to the window title, replacing a previous backend's tag.
    void applyBackendWindowTitle(SDL_Window* window, Backend backend);

    /// Creates the device and tags options.window's title with the backend actually used.
    std::unique_ptr<GraphicsDevice> createGraphicsDevice(const GraphicsDeviceOptions& options);
}

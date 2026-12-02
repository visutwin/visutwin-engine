// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.08.2026
//
// Backend naming and the window-title tag, apart from graphicsDeviceCreate.cpp so a Vulkan-only
// target can use them without linking the Metal backend.
//
#include "graphicsDeviceCreate.h"

#include <string>

namespace visutwin::canvas
{
    const char* backendName(const Backend backend)
    {
        switch (backend) {
            case Backend::Metal:  return "Metal";
            case Backend::Vulkan: return "Vulkan";
            case Backend::WebGPU: return "WebGPU";
        }
        return "Unknown";
    }

    void applyBackendWindowTitle(SDL_Window* window, const Backend backend)
    {
        if (!window) {
            return;
        }
        const char* current = SDL_GetWindowTitle(window);
        std::string title = current ? current : "";

        // Strip a previous backend's tag; only a KNOWN name, so "Example [WIP]" survives.
        if (!title.empty() && title.back() == ']') {
            const auto open = title.rfind(" [");
            if (open != std::string::npos) {
                const auto inner =
                    title.substr(open + 2, title.size() - open - 3);
                for (const auto candidate :
                        {Backend::Metal, Backend::Vulkan, Backend::WebGPU}) {
                    if (inner == backendName(candidate)) {
                        title.erase(open);
                        break;
                    }
                }
            }
        }

        title += " [";
        title += backendName(backend);
        title += "]";
        SDL_SetWindowTitle(window, title.c_str());
    }
}

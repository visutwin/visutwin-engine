// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
#pragma once

#include <memory>
#include <string>

#include "framework/xr/xrBackend.h"

namespace visutwin::canvas
{
    struct OpenXrOptions
    {
        /// The name the runtime shows for the application.
        std::string applicationName = "VisuTwin Engine";
        /// A handheld display (a phone or tablet) in place of a head-mounted one.
        bool handheld = false;
    };

    /**
     * The XR backend over the system's active OpenXR runtime; null in a build without
     * VISUTWIN_XR_OPENXR. Contacts the runtime only when a session is asked about. Views render into
     * the runtime's swapchain images; depth slices go out as projection layers, farthest first.
     */
    std::shared_ptr<XrBackend> createOpenXrBackend(const OpenXrOptions& options = {});
}

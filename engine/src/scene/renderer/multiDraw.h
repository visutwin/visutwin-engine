// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 31.10.2026
//
// Issues a mesh instance's draw, or its live sub-draws from its multi-draw list for the camera
// through GraphicsDevice::multiDraw. A skinned or morphed draw ignores the list.
//
#pragma once

#include <memory>
#include <vector>

#include "platform/graphics/graphicsDevice.h"
#include "scene/drawCommands.h"

namespace visutwin::canvas
{
    inline void drawWithCommands(GraphicsDevice& device, const Primitive& primitive,
        const std::shared_ptr<IndexBuffer>& indexBuffer, const int numInstances, const DrawCommands* commands)
    {
        if (!commands) {
            device.draw(primitive, indexBuffer, numInstances, -1, true, true);
            return;
        }
        // Reused between calls.
        static thread_local std::vector<MultiDrawCommand> live;
        live.clear();
        for (int i = 0; i < commands->count(); ++i) {
            if (commands->command(i).count > 0 && commands->command(i).instanceCount > 0) {
                live.push_back(commands->command(i));
            }
        }
        if (live.empty()) {
            // Nothing drawn: an instance buffer left bound would follow the next draw.
            device.setVertexBuffer(nullptr, 5);
            return;
        }
        device.multiDraw(primitive, indexBuffer, live);
    }
}

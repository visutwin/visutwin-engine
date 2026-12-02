// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.02.2026
//
#include "renderPassDepthGrab.h"

#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "scene/camera.h"
#include "sceneGrab.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    RenderPassDepthGrab::~RenderPassDepthGrab()
    {
        if (const auto device = this->device();
            device && _grabTexture && device->sceneDepthGrabMap() == _grabTexture.get()) {
            device->setSceneDepthGrabMap(nullptr);
        }
    }

    void RenderPassDepthGrab::before()
    {
        // Standalone only: inside a camera frame the frame publishes its own depth.
        if (_source || !_camera) {
            return;
        }
        const auto device = this->device();
        if (!device) {
            return;
        }
        // The back buffer's depth only for a camera rendering to it: another target without a depth
        // texture has none to publish.
        const auto sourceTarget = _camera->renderTarget();
        Texture* sceneDepth = sourceTarget ? sourceTarget->depthBuffer()
            : (device->backBuffer() ? device->backBuffer()->depthBuffer() : nullptr);
        device->setSceneDepthMap(sceneDepth);
    }

    void RenderPassDepthGrab::execute()
    {
        // Copy the post-opaque depth for SSR, without mips. In execute(), like the colour grab: for a
        // targetless pass before() and execute() run back to back anyway.
        const auto device = this->device();
        if (!device) {
            return;
        }
        const std::shared_ptr<RenderTarget> sourceTarget = _source
            ? _source : (_camera ? _camera->renderTarget() : nullptr);
        if (sourceTarget && sourceTarget != device->backBuffer() && !sourceTarget->depthBuffer()) {
            // A target whose depth is an internal buffer has none a copy can reach (a camera frame publishes
            // its prepass depth instead); copying would take the back buffer's.
            if (!_source && !_warnedNoDepthTexture) {
                spdlog::warn("RenderPassDepthGrab: camera target '{}' has no depth texture, so no scene depth "
                    "map; give it RenderTargetOptions::depthBuffer", sourceTarget->name());
                _warnedNoDepthTexture = true;
            }
            return;
        }
        if (Texture* destination = ensureGrabTexture(device.get(), sourceTarget.get(),
                _grabTexture, true, false, "sceneDepthGrab")) {
            device->copyRenderTarget(sourceTarget.get(), nullptr, destination);
            device->setSceneDepthGrabMap(destination);
            // The camera's own record; inside a camera frame the frame publishes its depth.
            if (_camera && !_source) {
                _camera->publishSceneDepthMap(_grabTexture, device->renderVersion(), false, false, false);
            }
        }
    }
}

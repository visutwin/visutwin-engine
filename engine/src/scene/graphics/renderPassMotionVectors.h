// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
#pragma once

#include <memory>
#include <vector>

#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class LayerComposition;
    class Renderer;
    class RenderTarget;
    class Texture;
    struct RenderAction;

    /**
     * Writes, for the mesh instances of one camera that moved or deformed since the previous
     * frame, how far each visible surface moved on screen (the motion program).
     *
     * A camera frame owns it and runs it after its scene passes: the pass draws into an
     * RGBA16F map of the scene's render size with the frame's scene depth attached, tested and
     * not written, so only the surface the scene shows at a pixel writes there. A written texel
     * holds uv - historyUv in xy and 1 in alpha; a texel left at the clear (alpha 0) belongs to
     * a surface that did not move, whose history is found through the scene depth as before.
     *
     * The map and its target persist across frames; what is drawn is taken each frame from
     * the camera's cull sets, the sublayers before the depth layer, as the depth prepass
     * takes them.
     */
    class RenderPassMotionVectors final : public RenderPass
    {
    public:
        RenderPassMotionVectors(const std::shared_ptr<GraphicsDevice>& device, Renderer* renderer,
            CameraComponent* cameraComponent);

        /// The camera's render actions of this frame and the composition they came from.
        void setFrame(const std::vector<RenderAction*>& actions, LayerComposition* composition, Renderer* renderer);

        /// Builds the map and its target over `sceneDepth`, again whenever that texture or its
        /// size changed. Called each frame after the frame's own resize.
        void syncTarget(Texture* sceneDepth);

        /// The motion-vector map; null before the first syncTarget.
        [[nodiscard]] const std::shared_ptr<Texture>& texture() const { return _texture; }

        /// How many instances the pass drew the last time it ran.
        [[nodiscard]] int drawCount() const { return _drawCount; }

        /// The depth bias of the pass's draws, in the units of GraphicsDevice::setDepthBias
        /// (constant, slope): the scene depth was written by another program, whose depth for
        /// the same surface need not match to the last bit.
        static constexpr float kDepthBias = -1.0f;
        static constexpr float kDepthBiasSlope = -1.0f;

        void execute() override;
        void after() override;

    private:
        Renderer* _renderer = nullptr;
        CameraComponent* _cameraComponent = nullptr;
        std::vector<RenderAction*> _actions;
        LayerComposition* _composition = nullptr;

        std::shared_ptr<Texture> _texture;
        std::shared_ptr<RenderTarget> _target;
        Texture* _sceneDepth = nullptr;
        int _width = 0;
        int _height = 0;
        int _drawCount = 0;
    };
}

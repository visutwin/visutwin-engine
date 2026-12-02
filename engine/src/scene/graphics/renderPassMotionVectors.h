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
     * The motion-vector map of one camera: for mesh instances that moved or deformed since the
     * previous frame, uv - historyUv in xy and 1 in alpha; alpha 0 where nothing moved. Drawn after
     * the scene passes against the scene depth (tested, not written), from the camera's cull sets as
     * the prepass takes them. AGENTS.md, motion vectors.
     */
    class RenderPassMotionVectors final : public RenderPass
    {
    public:
        RenderPassMotionVectors(const std::shared_ptr<GraphicsDevice>& device, Renderer* renderer,
            CameraComponent* cameraComponent);

        void setFrame(const std::vector<RenderAction*>& actions, LayerComposition* composition, Renderer* renderer);

        /// Builds the map and target over `sceneDepth`, again when that texture or its size changed.
        void syncTarget(Texture* sceneDepth);

        /// Null before the first syncTarget.
        [[nodiscard]] const std::shared_ptr<Texture>& texture() const { return _texture; }

        [[nodiscard]] int drawCount() const { return _drawCount; }

        /// Depth bias (constant, slope): the scene depth came from another program and may differ in the
        /// last bit.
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

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#pragma once

#include <functional>
#include <vector>

#include "core/math/matrix4.h"
#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class LayerComposition;
    class Scene;
    class Renderer;
    struct RenderAction;

    class Camera;
    class GraphicsDevice;
    class MeshInstance;
    class RenderTarget;

    /// The view-projection the prepass draws `camera`'s depth with into `target`, TAA jitter
    /// included: what a test against that depth projects with.
    Matrix4 prepassViewProjection(GraphicsDevice& device, Camera& camera, const RenderTarget* target);

    /// Visits every mesh instance the prepass draws for the camera this frame (depth writers of the
    /// sublayers before the depth layer), for passes drawing the same surfaces.
    void forEachPrepassMeshInstance(Renderer& renderer, CameraComponent& cameraComponent,
        const std::vector<RenderAction*>& actions, LayerComposition* composition,
        const std::function<void(MeshInstance*)>& visit);

    class RenderPassPrepass : public RenderPass
    {
    public:
        /// `actions` are the camera's render actions this frame and `composition` their composition.
        RenderPassPrepass(const std::shared_ptr<GraphicsDevice>& device, Scene* scene, Renderer* renderer,
            CameraComponent* cameraComponent, Texture* sceneDepthTexture, const std::shared_ptr<RenderPassOptions>& options,
            const std::vector<RenderAction*>& actions, LayerComposition* composition);

        void execute() override;
        void after() override;
        void prepareShaders() override;

    private:
        Scene* _scene = nullptr;
        Renderer* _renderer = nullptr;
        CameraComponent* _cameraComponent = nullptr;
        Texture* _sceneDepthTexture = nullptr;
        std::vector<RenderAction*> _actions;
        LayerComposition* _composition = nullptr;
    };
}

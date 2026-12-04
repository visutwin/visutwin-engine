// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.02.2026
//
#pragma once

#include <memory>
#include <vector>

#include "platform/graphics/renderPass.h"
#include "scene/composition/renderAction.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class Layer;
    class LayerComposition;
    class Scene;
    class Renderer;

    /**
     * Renders a set of layers with ONE camera: it clears for its first action only, and the
     * camera's directional shadows render before its first pass.
     */
    class RenderPassForward : public RenderPass
    {
    public:
        RenderPassForward(const std::shared_ptr<GraphicsDevice>& device,
            LayerComposition* layerComposition, Scene* scene, Renderer* renderer, CameraComponent* camera);

        /// Adds a render action of the pass's camera; one of another camera is refused.
        void addRenderAction(RenderAction* renderAction);

        /// Adds a layer the pass's camera renders, as an action the pass owns. With `autoClears`
        /// the first layer takes the camera's and the layer's clears, later ones the layer's.
        /// Call after init().
        void addLayer(Layer* layer, bool transparent, bool autoClears = true);

        /// Marks the pass as its camera's first / last of the frame, firing "prerender" /
        /// "postrender".
        void setCameraUse(const bool first, const bool last)
        {
            _firstCameraUse = first;
            _lastCameraUse = last;
        }
        /// Draws view `index` of a multi-view camera; prerender fires from the first view's
        /// passes only, postrender from the last's.
        void setView(const int index, const bool firstView, const bool lastView)
        {
            _viewIndex = index;
            _firstView = firstView;
            _lastView = lastView;
        }
        [[nodiscard]] int viewIndex() const { return _viewIndex; }
        [[nodiscard]] CameraComponent* camera() const { return _camera; }
        const std::vector<RenderAction*>& renderActions() const { return _renderActions; }

        /// Whether "prerender:layer" / "postrender:layer" fire for each action (on by default).
        void setLayerEvents(const bool fire) { _layerEvents = fire; }

        // Forward shaders output linear HDR (no tone mapping, no gamma).
        void setHdrPass(bool hdr) { _hdrPass = hdr; }
        bool hdrPass() const { return _hdrPass; }

        void before() override;
        void execute() override;
        /// Draws into a precompile pass, without the prerender / postrender events.
        void precompile() override;
        void after() override;
        void prepareShaders() override;

    private:
        void updateClears();
        bool validateRenderActionOrder() const;
        void renderRenderAction(RenderAction* renderAction, bool firstRenderAction);

        LayerComposition* _layerComposition = nullptr;
        Scene* _scene = nullptr;
        Renderer* _renderer = nullptr;
        CameraComponent* _camera = nullptr;
        std::vector<RenderAction*> _renderActions;
        std::vector<std::unique_ptr<RenderAction>> _ownedActions;
        bool _firstCameraUse = false;
        bool _lastCameraUse = false;

        int _viewIndex = -1;
        bool _firstView = true;
        bool _lastView = true;

        bool _hdrPass = false;
        bool _layerEvents = true;
        bool _linearOutput = false;   // set between before() and after(): this pass writes linear

        // Runtime parity checks for pass ordering.
        bool _beforeCalled = false;
        bool _executeCalled = false;
    };
}

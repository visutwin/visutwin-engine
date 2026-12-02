// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.11.2026
//
// Weighted blended order-independent transparency (McGuire and Bavoil, JCGT 2013) for a layer
// with Layer::setOrderIndependentTransparency: a targetless pass whose before-passes are the
// ACCUMULATION (the transparent sublayer into RGBA16F weighted colour + RGBA8 coverage, tested
// against the scene depth map in the shader, no depth attachment) and the COMPOSITE quad over
// the camera's target. The weight falls off with view depth (the paper's equation 7).
#pragma once

#include <memory>
#include <vector>

#include "platform/graphics/renderPass.h"

namespace visutwin::canvas
{
    class BlendState;
    class CameraComponent;
    class LayerComposition;
    class Renderer;
    class RenderPassForward;
    class RenderPassShaderQuad;
    class RenderTarget;
    class Scene;
    class Texture;
    struct RenderAction;

    /// Whether `action` is drawn by a RenderPassOit: an OIT layer's transparent sublayer drawn by
    /// a camera's layers (not its own passes).
    bool isOrderIndependentAction(const RenderAction& action);

    class RenderPassOit : public RenderPass
    {
    public:
        RenderPassOit(const std::shared_ptr<GraphicsDevice>& device, LayerComposition* layerComposition,
            Scene* scene, Renderer* renderer, CameraComponent* camera);
        ~RenderPassOit() override;

        /// Sets this frame's `actions` (all of `camera`), composited over `target` (null: the back
        /// buffer). `hdr` for a camera frame's scene target. With `cameraEvents` the accumulation
        /// fires the camera's prerender / postrender. Call before the pass joins the frame graph.
        void setup(const std::vector<RenderAction*>& actions, const std::shared_ptr<RenderTarget>& target,
            int width, int height, bool hdr, bool cameraEvents);

        void setLayerComposition(LayerComposition* layerComposition) { _layerComposition = layerComposition; }

        /// The composite pass (the last to write the camera's target).
        RenderPass* compositePass() const;

        Texture* accumulationTexture() const { return _accumulation.get(); }
        Texture* coverageTexture() const { return _coverage.get(); }

        /// Attachment 0 adds (ONE, ONE), attachment 1 is premultiplied "over" of the coverage.
        static const std::shared_ptr<BlendState>& accumulationBlendState();
        static const std::shared_ptr<BlendState>& compositeBlendState();

    private:
        void ensureTargets(int width, int height);

        LayerComposition* _layerComposition;
        Scene* _scene;
        Renderer* _renderer;
        CameraComponent* _camera;
        std::shared_ptr<Texture> _accumulation;
        std::shared_ptr<Texture> _coverage;
        std::shared_ptr<RenderTarget> _target;
        std::shared_ptr<RenderPassForward> _accumulatePass;
        std::shared_ptr<RenderPassShaderQuad> _compositePass;
        std::vector<std::shared_ptr<RenderAction>> _ownedActions;
    };
}

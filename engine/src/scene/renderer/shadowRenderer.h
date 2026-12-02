// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <memory>

#include "../camera.h"
#include "../light.h"

namespace visutwin::canvas
{
    class LightTextureAtlas;
    class Renderer;
    class ComponentRegistry;

    class ShadowRenderer
    {
    public:
        ShadowRenderer() = default;

        /// The registry the casters come from, refreshed at every frame graph build.
        ComponentRegistry* componentRegistry() const { return _componentRegistry; }
        void setComponentRegistry(ComponentRegistry* registry) { _componentRegistry = registry; }

        /// Where visibility ranges are measured from in a shadow pass with no camera of its own:
        /// the frame's shadow-fit camera. Null: ranges not applied.
        const Vector3* lodViewer() const { return _hasLodViewer ? &_lodViewer : nullptr; }
        void setLodViewer(const Vector3* viewer)
        {
            _hasLodViewer = viewer != nullptr;
            _lodViewer = viewer ? *viewer : Vector3();
        }

        /// Whether the light's shadow re-renders this frame. PURE: one-shot requests are
        /// consumed by Renderer::consumeOneShotShadows.
        bool needsShadowRendering(const Light* light) const;

        Camera* prepareFace(Light* light, Camera* camera, int face);

        LightRenderData* getLightRenderData(Light* light, Camera* camera, int face);

        void setupRenderPass(RenderPass* renderPass, Camera* shadowCamera, bool clearRenderTarget);

        static std::unique_ptr<Camera> createShadowCamera(ShadowType shadowType, LightType type, int face);

    private:
        ComponentRegistry* _componentRegistry = nullptr;
        Vector3 _lodViewer;
        bool _hasLodViewer = false;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <memory>
#include <vector>

#include "framework/components/component.h"
#include "scene/gsplat/gsplatResource.h"

namespace visutwin::canvas
{
    /**
     * Renders a Gaussian splat set: assign a GSplatResource and the component attaches a splat
     * mesh instance, with its depth sorter, to the entity's RenderComponent.
     */
    class GSplatComponent : public Component
    {
    public:
        GSplatComponent(IComponentSystem* system, Entity* entity);
        ~GSplatComponent() override;

        void initializeComponentData() override {}
        void cloneFrom(const Component* source) override;


        void setResource(const std::shared_ptr<GSplatResource>& resource);
        const std::shared_ptr<GSplatResource>& resource() const { return _resource; }

        /// Each splat casts as an opaque footprint clipped below alphaClip().
        bool castShadows() const { return _castShadows; }
        void setCastShadows(bool value);

        /// Higher thins the shadow to the splats' dense cores.
        float alphaClip() const { return _alphaClip; }
        void setAlphaClip(float value);

        /// GPU sort and cull per camera and frame instead of the sorting thread
        /// (GSplatInstance::setGpuSort).
        bool gpuSort() const { return _gpuSort; }
        void setGpuSort(bool value);

    private:
        void applySettings();

        std::shared_ptr<GSplatResource> _resource;
        bool _castShadows = false;
        float _alphaClip = 0.3f;
        bool _gpuSort = false;
        // Removed again when the resource is replaced or cleared.
        MeshInstance* _meshInstance = nullptr;
    };
}

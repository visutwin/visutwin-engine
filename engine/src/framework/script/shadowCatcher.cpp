// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#include "shadowCatcher.h"

#include "spdlog/spdlog.h"

#include "framework/entity.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"

namespace visutwin::canvas
{
    void ShadowCatcher::setPlaneScale(float value)
    {
        _planeScale = value;
        if (_planeEntity) {
            _planeEntity->setLocalScale(_planeScale, 1.0f, _planeScale);
        }
    }

    void ShadowCatcher::setYOffset(float value)
    {
        _yOffset = value;
        if (_planeEntity) {
            _planeEntity->setLocalPosition(0.0f, _yOffset, 0.0f);
        }
    }

    void ShadowCatcher::initialize()
    {
        auto* owner = entity();
        if (!owner || !owner->engine()) {
            spdlog::error("ShadowCatcher::initialize — no owner entity or engine");
            return;
        }

        _planeEntity = new Entity();
        _planeEntity->setEngine(owner->engine());

        _material = new StandardMaterial();
        _material->setName("shadow-catcher");
        _material->setDiffuse(Color(0.0f, 0.0f, 0.0f, 1.0f));
        _material->setSpecular(Color(0.0f, 0.0f, 0.0f, 1.0f));
        _material->setEmissive(Color(0.0f, 0.0f, 0.0f, 1.0f));
        _material->setUseSkybox(false);
        _material->setUseFog(false);
        _material->setShadowCatcher(true);

        auto blendState = std::make_shared<BlendState>(BlendState::multiplicativeBlend());
        _material->setBlendState(blendState);
        _material->setTransparent(true);

        // No depth write, so the plane occludes nothing behind it.
        auto depthState = std::make_shared<DepthState>(DepthState::noWrite());
        _material->setDepthState(depthState);

        auto* renderComp = static_cast<RenderComponent*>(_planeEntity->addComponent<RenderComponent>());
        if (renderComp) {
            renderComp->setMaterial(_material);
            renderComp->setType("plane");

            for (auto* mi : renderComp->meshInstances()) {
                mi->setCastShadows(false);
            }
            spdlog::info("ShadowCatcher: RenderComponent created, {} mesh instances",
                renderComp->meshInstances().size());
        } else {
            spdlog::error("ShadowCatcher: failed to add RenderComponent to plane entity");
        }

        _planeEntity->setLocalPosition(0.0f, _yOffset, 0.0f);
        _planeEntity->setLocalScale(Vector3(_planeScale, 1.0f, _planeScale));

        owner->addChild(_planeEntity);

        spdlog::info("ShadowCatcher: created {}x{} shadow plane at y={:.1f}, transparent={}, shadowCatcher={}",
            _planeScale, _planeScale, _yOffset, _material->transparent(), _material->shadowCatcher());
    }
}

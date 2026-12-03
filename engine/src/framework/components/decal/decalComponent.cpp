// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
#include "decalComponent.h"

#include "framework/components/componentRegistry.h"

namespace visutwin::canvas
{
    DecalComponent::DecalComponent(IComponentSystem* system, Entity* entity)
        : Component(system, entity)
    {
        listInstance(this);
    }

    DecalComponent::~DecalComponent()
    {
        unlistInstance();
    }

    void DecalComponent::cloneFrom(const Component* source)
    {
        if (const auto* src = dynamic_cast<const DecalComponent*>(source)) {
            _texture = src->_texture;
            _normalMap = src->_normalMap;
            _textureOwner = src->_textureOwner;
            _normalMapOwner = src->_normalMapOwner;
            _color = src->_color;
            _opacity = src->_opacity;
            _normalStrength = src->_normalStrength;
            _angleFade = src->_angleFade;
            _edgeFade = src->_edgeFade;
            _priority = src->_priority;
            _layers = src->_layers;
        }
    }
}

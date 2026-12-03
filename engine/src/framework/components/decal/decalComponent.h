// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// A projected decal: an image laid onto the surfaces inside the entity's unit box, projected
// down local -Y with its top row at local -Z. An entry of the cluster grid, not a draw: applied
// to the surface's albedo and normal before lighting, under clustered lighting only (AGENTS.md,
// projected decals).
//
// DEVIATION: no upstream counterpart; upstream's decals are meshes (mesh-decals).
//
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "core/math/color.h"
#include "framework/components/component.h"
#include "scene/constants.h"

namespace visutwin::canvas
{
    class Texture;

    class DecalComponent : public Component
    {
    public:
        DecalComponent(IComponentSystem* system, Entity* entity);
        ~DecalComponent() override;

        void initializeComponentData() override {}
        void cloneFrom(const Component* source) override;

        /// rgb sRGB colour, alpha coverage; clamp its addressing. Borrowed, unless an owner is given,
        /// which the decal holds while it uses the texture. Null draws the colour alone over the box.
        Texture* texture() const { return _texture; }
        void setTexture(Texture* texture, std::shared_ptr<const void> owner = {})
        {
            _texture = texture;
            _textureOwner = texture ? std::move(owner) : nullptr;
        }

        /// Tangent-space; strength 0-1 bends the surface normal toward it. Owned as the texture is.
        Texture* normalMap() const { return _normalMap; }
        void setNormalMap(Texture* texture, std::shared_ptr<const void> owner = {})
        {
            _normalMap = texture;
            _normalMapOwner = texture ? std::move(owner) : nullptr;
        }
        float normalStrength() const { return _normalStrength; }
        void setNormalStrength(const float value) { _normalStrength = std::clamp(value, 0.0f, 1.0f); }

        /// Authored sRGB.
        const Color& color() const { return _color; }
        void setColor(const Color& color) { _color = color; }
        float opacity() const { return _opacity; }
        void setOpacity(const float value) { _opacity = std::clamp(value, 0.0f, 1.0f); }

        /// Fully applied where cos(surface normal, box +Y) is at least this, fading to nothing at 90
        /// degrees; never on a surface facing away.
        float angleFade() const { return _angleFade; }
        void setAngleFade(const float value) { _angleFade = std::clamp(value, 0.0f, 1.0f); }

        /// Fraction of the box depth over which it fades toward the top and bottom faces.
        float edgeFade() const { return _edgeFade; }
        void setEdgeFade(const float value) { _edgeFade = std::clamp(value, 0.0f, 0.5f); }

        /// Lower first (the higher lies on top), creation order where equal.
        int priority() const { return _priority; }
        void setPriority(const int value) { _priority = value; }

        /// Empty: all layers.
        const std::vector<int>& layers() const { return _layers; }
        void setLayers(const std::vector<int>& layers) { _layers = layers; }
        bool rendersLayer(const int layerId) const
        {
            return _layers.empty() || std::find(_layers.begin(), _layers.end(), layerId) != _layers.end();
        }

    private:
        Texture* _texture = nullptr;
        Texture* _normalMap = nullptr;
        std::shared_ptr<const void> _textureOwner;
        std::shared_ptr<const void> _normalMapOwner;
        Color _color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        float _opacity = 1.0f;
        float _normalStrength = 1.0f;
        float _angleFade = 0.25f;
        float _edgeFade = 0.1f;
        int _priority = 0;
        std::vector<int> _layers = {LAYERID_WORLD};
    };
}

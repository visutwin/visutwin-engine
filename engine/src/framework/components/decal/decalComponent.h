// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// A projected decal: an image laid onto whatever surfaces lie inside the entity's box, as they
// are shaded. The box is the unit cube [-0.5, 0.5]^3 under the entity's world transform (its scale
// is the decal's size and depth), and the image is projected down the box's local -Y, like a
// spot light, with its top row at the box's local -Z, so a decal seen from its projector shows
// the image as drawn.
//
// A decal is drawn by no draw of its own: it is an entry of the cluster grid
// (WorldClusters::update), found by the fragments inside its box, and applied to their base
// colour and normal before they are lit, so it is lit, shadowed and reflected with the surface.
// The images are read through the bindless table at the surface's own mip, so any texture
// works, at any size, with no atlas. Under clustered lighting only (the default). A material
// opts out with StandardMaterial::setReceiveDecals(false).
//
// DEVIATION: no upstream counterpart; upstream's decals are meshes (mesh-decals).
//
#pragma once

#include <algorithm>
#include <cstdint>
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

        /// The image: rgb a colour authored in sRGB, alpha its coverage. Borrowed: keep it alive
        /// while the decal draws. Null draws the colour alone over the whole box.
        Texture* texture() const { return _texture; }
        void setTexture(Texture* texture) { _texture = texture; }

        /// A tangent-space normal map laid on the surface with the image (null: none), and how
        /// far it bends the surface's normal toward its own (0-1).
        Texture* normalMap() const { return _normalMap; }
        void setNormalMap(Texture* texture) { _normalMap = texture; }
        float normalStrength() const { return _normalStrength; }
        void setNormalStrength(const float value) { _normalStrength = std::clamp(value, 0.0f, 1.0f); }

        /// What the image is multiplied by (authored in sRGB, as a material's colours), and the
        /// coverage scale.
        const Color& color() const { return _color; }
        void setColor(const Color& color) { _color = color; }
        float opacity() const { return _opacity; }
        void setOpacity(const float value) { _opacity = std::clamp(value, 0.0f, 1.0f); }

        /// Where the decal fades on surfaces turned away from the projector: fully applied where
        /// the cosine between the surface normal and the box's +Y is at least this, fading to
        /// nothing at 90 degrees (a wall under a floor decal), never on a surface facing away.
        float angleFade() const { return _angleFade; }
        void setAngleFade(const float value) { _angleFade = std::clamp(value, 0.0f, 1.0f); }

        /// The fraction of the box's depth (local Y) over which the decal fades out toward its
        /// top and bottom faces, so a surface leaving the box does not end it with a hard edge.
        float edgeFade() const { return _edgeFade; }
        void setEdgeFade(const float value) { _edgeFade = std::clamp(value, 0.0f, 0.5f); }

        /// Overlapping decals are applied in this order, lower first (the higher lies on top),
        /// and in creation order where equal.
        int priority() const { return _priority; }
        void setPriority(const int value) { _priority = value; }

        /// The layers whose surfaces take the decal; empty: all.
        const std::vector<int>& layers() const { return _layers; }
        void setLayers(const std::vector<int>& layers) { _layers = layers; }
        bool rendersLayer(const int layerId) const
        {
            return _layers.empty() || std::find(_layers.begin(), _layers.end(), layerId) != _layers.end();
        }

    private:
        Texture* _texture = nullptr;
        Texture* _normalMap = nullptr;
        Color _color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        float _opacity = 1.0f;
        float _normalStrength = 1.0f;
        float _angleFade = 0.25f;
        float _edgeFade = 0.1f;
        int _priority = 0;
        std::vector<int> _layers = {LAYERID_WORLD};
    };
}

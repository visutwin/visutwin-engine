// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 24.10.2026
//
// Clickable icons marking attached entities that draw no mesh (lights, cameras, particles,
// animations, scripts). Clicking one fires `icon:select` (GraphNode*).
//
// DEVIATION: no audio listener or sound components exist here, so their glyphs never show.
//
#pragma once

#include <memory>
#include <optional>

#include "core/math/color.h"
#include "framework/gizmo/gizmo.h"
#include "framework/gizmo/overlay/iconGlyphs.h"

namespace visutwin::canvas
{
    class Entity;
    class OverlayRenderer;

    struct IconGizmoTheme
    {
        Color base;
        Color occluded;
        Color backdrop;
    };

    struct IconGizmoThemePartial
    {
        std::optional<Color> base, occluded, backdrop;
    };

    class IconGizmo final : public Gizmo
    {
    public:
        static constexpr const char* EVENT_ICONSELECT = "icon:select";

        IconGizmo(CameraComponent* camera, std::shared_ptr<Layer> layer);
        ~IconGizmo() override;

        /// Draws a light's icon in the light's colour instead of the theme's.
        bool useLightColor = false;

        /// The icon size in points (24).
        float iconSize() const;
        void setIconSize(float value);

        const IconGizmoTheme& theme() const { return _theme; }
        void setTheme(const IconGizmoThemePartial& partial);

        /// The node whose icon was picked by a mesh instance, or null.
        GraphNode* getIconNode(const MeshInstance* meshInstance) const;

        /// The icon an entity shows, if any.
        std::optional<OverlayIcon> iconOf(Entity* entity) const;

        const OverlayRenderer& renderer() const { return *_renderer; }

        void prerender() override;
        void destroy() override;

    protected:
        void updateRotation() override {}
        void updateScale() override {}

    private:
        IconGizmoTheme _theme;
        std::unique_ptr<OverlayRenderer> _renderer;
    };
}

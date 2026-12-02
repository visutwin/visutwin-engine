// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// AnnotationManager: clickable hotspots with tooltips on scene entities.
//
// Each annotation is a camera-facing quad drawn twice, depth-tested and then on top at
// `behindOpacity`, sized every frame to `hotspotSize` pixels.
//
// DEVIATIONS, all where upstream uses the browser:
// - hotspots and the tooltip are UI ELEMENTS on a screen this manager creates, so the
//   application must register the Screen and Element systems and supply an ElementInput, or
//   the hotspots cannot be clicked.
// - text needs FONTS (setFonts); the hotspot label is rasterised from the bold MSDF atlas.
// - a press no hotspot took hides the tooltip, read from the engine's Mouse and TouchDevice.
// - the quads hang under a child node of the annotation's entity, so nothing else parented
//   to it is turned or scaled.
// - no near/far depth clamp of the quad: a hotspot nearer than the near plane is clipped.
//
#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "script.h"
#include "scriptRegistry.h"
#include "core/math/color.h"

namespace visutwin::canvas
{
    class Annotation;
    class CameraComponent;
    class ElementComponent;
    class Entity;
    class Layer;
    class Sprite;
    class StandardMaterial;
    class Texture;
    class TextureAtlas;
    struct FontResource;

    /**
     * Draws every annotation of a scene and handles hover and clicks; add it to one entity.
     * Annotations register through the engine's `annotation:add` / `annotation:remove`.
     */
    class AnnotationManager : public Script
    {
    public:
        SCRIPT_NAME("annotationManager")

        ~AnnotationManager() override;

        /// In points.
        float hotspotSize() const { return _hotspotSize; }
        void setHotspotSize(float value);

        const Color& hotspotColor() const { return _hotspotColor; }
        void setHotspotColor(const Color& value);

        const Color& hoverColor() const { return _hoverColor; }
        void setHoverColor(const Color& value);

        /// When not occluded.
        float opacity() const { return _opacity; }
        void setOpacity(const float value) { _opacity = value; }

        /// When behind geometry.
        float behindOpacity() const { return _behindOpacity; }
        void setBehindOpacity(const float value) { _behindOpacity = value; }

        /// In seconds. DEVIATION: 0 by default (upstream fades over 0.2 s), so the tooltip
        /// shows and hides at once.
        float tooltipFadeSeconds() const { return _tooltipFadeSeconds; }
        void setTooltipFadeSeconds(const float seconds) { _tooltipFadeSeconds = std::max(seconds, 0.0f); }

        /// DEVIATION: the fonts for all text (upstream uses the browser's). Set before the first
        /// annotation registers; borrowed, so they must outlive this.
        void setFonts(FontResource* regular, FontResource* bold);

        Annotation* activeAnnotation() const { return _activeAnnotation; }
        Annotation* hoverAnnotation() const { return _hoverAnnotation; }

        void initialize() override;

        /// Runs the tooltip's fade and the hide timer (the fade time).
        void update(float dt) override;

    private:
        struct Resources
        {
            Annotation* annotation = nullptr;
            // Child of the annotation entity: the camera-facing, screen-sized node.
            Entity* holder = nullptr;
            Entity* hotspot = nullptr;   // the clickable element on the screen
            std::unique_ptr<Texture> texture;
            std::shared_ptr<StandardMaterial> materials[2];   // base, overlay
            float appliedOpacity[2] = {-1.0f, -1.0f};
            std::vector<EventHandlePtr> eventHandles;
        };

        Resources* resourcesFor(const Annotation* annotation);

        std::unique_ptr<Texture> createHotspotTexture(const std::string& label) const;
        std::shared_ptr<StandardMaterial> createHotspotMaterial(Texture* texture, float opacity, bool depth) const;

        void registerAnnotation(Annotation* annotation);
        void unregisterAnnotation(Annotation* annotation);

        void setAnnotationHover(Annotation* annotation, bool hover);
        void showTooltip(Annotation* annotation);
        void hideTooltip(Annotation* annotation);
        void hideAnnotationElements(Annotation* annotation, Resources& resources);
        void layoutTooltip();

        void onLabelChange(Annotation* annotation);
        void onAnnotationEnable(Annotation* annotation);
        void onAnnotationDisable(Annotation* annotation);

        void createTooltip();
        void prerender();
        void teardown();
        void clearScreen();

        float _hotspotSize = 25.0f;
        Color _hotspotColor = Color(0.8f, 0.8f, 0.8f, 1.0f);
        Color _hoverColor = Color(1.0f, 0.4f, 0.0f, 1.0f);
        float _opacity = 1.0f;
        float _behindOpacity = 0.25f;
        float _tooltipFadeSeconds = 0.0f;

        FontResource* _regularFont = nullptr;
        FontResource* _boldFont = nullptr;

        Entity* _camera = nullptr;
        std::shared_ptr<Layer> _layers[2];

        Entity* _screen = nullptr;
        ElementComponent* _tooltip = nullptr;
        ElementComponent* _arrow = nullptr;
        ElementComponent* _title = nullptr;
        ElementComponent* _text = nullptr;
        std::unique_ptr<Texture> _panelTexture;
        std::unique_ptr<Texture> _arrowTexture;
        std::shared_ptr<TextureAtlas> _panelAtlas;
        std::shared_ptr<Sprite> _panelSprite;

        // `_fade` runs 0..1 over the fade time, eased; `_hideTimer` counts down the hide delay.
        bool _tooltipShown = false;
        float _fade = 0.0f;
        float _appliedFade = -1.0f;
        float _hideTimer = 0.0f;
        Annotation* _hidePending = nullptr;

        // In registration order.
        std::vector<std::unique_ptr<Resources>> _annotationResources;

        Annotation* _activeAnnotation = nullptr;
        Annotation* _hoverAnnotation = nullptr;

        bool _tornDown = false;
        std::vector<EventHandlePtr> _handles;
    };
}

REGISTER_SCRIPT(visutwin::canvas::AnnotationManager, "annotationManager")

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.09.2026
//
// A scroll view: a content element dragged or wheel-scrolled inside a viewport element (usually a
// mask), with optional scrollbars. The scroll runs 0 to 1 per axis, from the content's left and
// TOP edges. A drag past `dragThreshold` turns off the content children's input until it ends.
//
// DEVIATIONS: no `element:add` / `scrollbar:add` events, so the system binds after each update
// (`refreshBindings`); the settings upstream leaves undefined default to both axes, Bounce, 0.1
// and 0.05, and act only after release; a wheel notch is 100 pixels.
//
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "framework/destroyWatch.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "framework/components/component.h"
#include "framework/components/layoutgroup/layoutCalculator.h"

namespace visutwin::canvas
{
    class ElementComponent;
    class ElementDragHelper;
    class Entity;
    class ScrollbarComponent;
    struct ElementInputEvent;

    /// What happens past an end of the content.
    enum class ScrollMode
    {
        /// Stops at the ends.
        Clamp = 0,
        /// Goes past them while dragged, and springs back.
        Bounce = 1,
        /// No ends.
        Infinite = 2
    };

    /// When a scrollbar is shown.
    enum class ScrollbarVisibility
    {
        ShowAlways = 0,
        /// Only while the content is larger than the viewport on that axis.
        ShowWhenRequired = 1
    };

    class ScrollViewComponent : public Component
    {
    public:
        ScrollViewComponent(IComponentSystem* system, Entity* entity);
        ~ScrollViewComponent() override;

        void initializeComponentData() override { refreshBindings(); }
        void cloneFrom(const Component* source) override;
        void resolveClonedReferences(const Component* source, const CloneNodeMap& map) override;
        void onEnable() override;
        void onDisable() override;


        bool horizontal() const { return _horizontal; }
        void setHorizontal(bool value);
        bool vertical() const { return _vertical; }
        void setVertical(bool value);
        ScrollMode scrollMode() const { return _scrollMode; }
        void setScrollMode(const ScrollMode value) { _scrollMode = value; }
        /// How far the content bounces back each frame in Bounce mode: 0 at once, larger slower.
        float bounceAmount() const { return _bounceAmount; }
        void setBounceAmount(const float value) { _bounceAmount = value; }
        /// How fast a flicked content slows down, 0 (never) to 1 (at once).
        float friction() const { return _friction; }
        void setFriction(const float value) { _friction = value; }
        /// In content units.
        float dragThreshold() const { return _dragThreshold; }
        void setDragThreshold(const float value) { _dragThreshold = value; }
        bool useMouseWheel() const { return _useMouseWheel; }
        void setUseMouseWheel(const bool value) { _useMouseWheel = value; }
        const Vector2& mouseWheelSensitivity() const { return _mouseWheelSensitivity; }
        void setMouseWheelSensitivity(const Vector2& value) { _mouseWheelSensitivity = value; }
        ScrollbarVisibility horizontalScrollbarVisibility() const { return _visibility[0]; }
        void setHorizontalScrollbarVisibility(const ScrollbarVisibility value) { _visibility[0] = value; }
        ScrollbarVisibility verticalScrollbarVisibility() const { return _visibility[1]; }
        void setVerticalScrollbarVisibility(const ScrollbarVisibility value) { _visibility[1] = value; }

        Entity* viewportEntity() const { return _viewport.entity; }
        void setViewportEntity(Entity* entity);
        /// A child of the viewport, anchored and pivoted at its top-left.
        Entity* contentEntity() const { return _content.entity; }
        void setContentEntity(Entity* entity);
        Entity* horizontalScrollbarEntity() const { return _scrollbars[0].entity; }
        void setHorizontalScrollbarEntity(Entity* entity) { setScrollbarEntity(0, entity); }
        Entity* verticalScrollbarEntity() const { return _scrollbars[1].entity; }
        void setVerticalScrollbarEntity(Entity* entity) { setScrollbarEntity(1, entity); }

        /// 0 to 1 on each axis (past them while bouncing); setting it stops any fling.
        const Vector2& scroll() const { return _scroll; }
        void setScroll(const Vector2& value) { onSetScroll(value.x, value.y, true); }

        /// The fling and bounce, and the scrollbars' visibility.
        void update();
        /// Binds newly added elements and scrollbars; called after each update.
        void refreshBindings();

    private:
        /// An entity the view refers to, its bound element or scrollbar, and the subscriptions.
        struct Binding
        {
            Entity* entity = nullptr;
            DestroyWatch destroyed;
            ElementComponent* element = nullptr;
            ScrollbarComponent* scrollbar = nullptr;
            std::vector<EventHandlePtr> handles;
        };

        void setBindingEntity(Binding& binding, Entity* entity);
        void unbind(Binding& binding);
        void setScrollbarEntity(int axis, Entity* entity);

        void onSetScroll(std::optional<float> x, std::optional<float> y, bool resetVelocity);
        bool updateAxis(std::optional<float> scrollValue, int axis);
        float determineNewScrollValue(float scrollValue, int axis);
        void syncAll();
        void syncContentPosition(int axis);
        void syncScrollbarPosition(int axis);
        void syncScrollbarEnabledState(int axis);

        void onContentDragStart();
        void onContentDragEnd();
        void onContentDragMove(const Vector3& position);
        void onMouseWheel(const ElementInputEvent* event);
        void setScrollFromContentPosition(const Vector3& position);
        void setVelocityFromContentPositionDelta(const Vector3& position);
        void setVelocityFromOvershoot(float scrollValue, int axis);
        Vector2 contentPositionToScrollValue(const Vector3& position) const;
        Vector2 applyScrollValueTension(Vector2 scrollValue) const;
        void enableContentInput();
        void disableContentInput();

        bool scrollingEnabled(const int axis) const { return axis == 0 ? _horizontal : _vertical; }
        bool isDragging() const;
        float viewportSize(int axis) const;
        float contentSize(int axis) const;
        bool contentIsLargerThanViewport(int axis) const { return contentSize(axis) > viewportSize(axis); }
        float maxOffset(int axis, std::optional<float> contentSizeOverride = std::nullopt) const;
        float maxScrollValue(int axis) const { return contentIsLargerThanViewport(axis) ? 1.0f : 0.0f; }
        float scrollbarHandleSize(int axis) const;
        float toOvershoot(float scrollValue, int axis) const;
        bool hasOvershoot(int axis) const { return std::abs(toOvershoot(axisOf(_scroll, axis), axis)) > 0.001f; }
        static float sign(const int axis) { return axis == 0 ? 1.0f : -1.0f; }
        static float axisOf(const Vector2& v, const int axis) { return axis == 0 ? v.x : v.y; }
        static float& axisOf(Vector2& v, const int axis) { return axis == 0 ? v.x : v.y; }


        bool _horizontal = true;
        bool _vertical = true;
        ScrollMode _scrollMode = ScrollMode::Bounce;
        float _bounceAmount = 0.1f;
        float _friction = 0.05f;
        float _dragThreshold = 10.0f;
        bool _useMouseWheel = true;
        Vector2 _mouseWheelSensitivity = Vector2(1.0f, 1.0f);
        std::array<ScrollbarVisibility, 2> _visibility = {ScrollbarVisibility::ShowAlways,
                                                          ScrollbarVisibility::ShowAlways};

        Binding _self;
        Binding _viewport;
        Binding _content;
        std::array<Binding, 2> _scrollbars;
        std::array<bool, 2> _scrollbarUpdateFlags = {false, false};
        std::unique_ptr<ElementDragHelper> _contentDragHelper;

        Vector2 _scroll = Vector2(0.0f, 0.0f);
        Vector3 _velocity;
        Vector3 _dragStartPosition;
        std::optional<Vector3> _prevContentDragPosition;
        std::array<std::optional<float>, 2> _prevContentSizes;
        bool _disabledContentInput = false;
        /// Elements whose input a drag turned off, by serial so a destroyed one is skipped.
        std::vector<std::pair<ElementComponent*, uint64_t>> _disabledContentInputElements;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.09.2026
//
// Makes an element (with `useInput`) draggable in its own plane, in its parent's units,
// optionally along one axis; fires `drag:start`, `drag:move` (the new local position) and
// `drag:end`. Holds the element by pointer: its owner destroys it on the element's `beforeremove`.
//
#pragma once

#include <vector>

#include "core/eventHandler.h"
#include "core/math/vector3.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class ElementComponent;
    struct ElementInputEvent;

    /// The axis a drag is constrained to: x, y or none.
    enum class DragAxis
    {
        None,
        X,
        Y
    };

    class ElementDragHelper : public EventHandler
    {
    public:
        explicit ElementDragHelper(ElementComponent* element, DragAxis axis = DragAxis::None);
        ~ElementDragHelper();
        ElementDragHelper(const ElementDragHelper&) = delete;
        ElementDragHelper& operator=(const ElementDragHelper&) = delete;

        ElementComponent* element() const { return _element; }
        DragAxis axis() const { return _axis; }

        /// While false, a press starts no drag and moves move nothing.
        bool enabled() const { return _enabled; }
        void setEnabled(const bool value) { _enabled = value; }
        bool isDragging() const { return _isDragging; }

    private:
        void onPress(ElementInputEvent* event);
        void onRelease();
        void onMove(ElementInputEvent* event);
        void toggleDragListeners(bool on);
        /// Where the pointer meets the element's plane, in parent units; false on a miss.
        bool screenToLocal(const ElementInputEvent& event, Vector3& point) const;
        void calculateDragScale();

        ElementComponent* _element;
        DragAxis _axis;
        bool _enabled = true;
        bool _isDragging = false;
        CameraComponent* _dragCamera = nullptr;
        Vector3 _dragScale;
        Vector3 _dragStartMousePosition;
        Vector3 _dragStartHandlePosition;
        std::vector<EventHandlePtr> _lifecycleHandles;
        std::vector<EventHandlePtr> _dragHandles;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.09.2026
//
// A scrollbar: the entity's element is the track, `handleEntity`'s the handle, sized to
// `handleSize` and placed at `value` (0 at the left, or the TOP of a vertical track; anchor the
// handle to that edge). Dragging fires `set:value`. DEVIATION: no `element:add` event exists, so
// the system binds the elements after each update (`refreshBindings`).
//
#pragma once

#include <memory>
#include <vector>

#include "framework/destroyWatch.h"
#include "framework/components/component.h"
#include "framework/components/layoutgroup/layoutCalculator.h"

namespace visutwin::canvas
{
    class ElementComponent;
    class ElementDragHelper;
    class Entity;

    class ScrollbarComponent : public Component
    {
    public:
        ScrollbarComponent(IComponentSystem* system, Entity* entity);
        ~ScrollbarComponent() override;

        void initializeComponentData() override { refreshBindings(); }
        void cloneFrom(const Component* source) override;
        void resolveClonedReferences(const Component* source, const CloneNodeMap& map) override;
        void onEnable() override;
        void onDisable() override;


        Orientation orientation() const { return _orientation; }
        void setOrientation(Orientation value);
        /// 0 to 1; fires `set:value` when it changes.
        float value() const { return _value; }
        void setValue(float value);
        /// The handle's length as a fraction of the track's, 0 to 1.
        float handleSize() const { return _handleSize; }
        void setHandleSize(float value);
        /// Reads null once the entity is destroyed.
        Entity* handleEntity() const { return _handleEntity; }
        void setHandleEntity(Entity* entity);

        /// Binds a newly added track or handle element; called after each update.
        void refreshBindings();

    private:
        void bindTrackElement(ElementComponent* element);
        void unbindTrackElement();
        void bindHandleElement(ElementComponent* element);
        void unbindHandleElement();
        void rebuildDragHelper();
        void onHandleDrag(float position);
        void updateHandlePositionAndSize();

        float trackLength() const;
        float handleLength() const { return trackLength() * _handleSize; }
        float usableTrackLength() const;
        float sign() const { return _orientation == Orientation::Horizontal ? 1.0f : -1.0f; }

        Orientation _orientation = Orientation::Horizontal;
        float _value = 0.0f;
        float _handleSize = 0.0f;
        Entity* _handleEntity = nullptr;
        DestroyWatch _handleEntityDestroyed;
        ElementComponent* _trackElement = nullptr;
        std::vector<EventHandlePtr> _trackHandles;
        ElementComponent* _handleElement = nullptr;
        std::vector<EventHandlePtr> _handleHandles;
        std::unique_ptr<ElementDragHelper> _dragHelper;
    };
}

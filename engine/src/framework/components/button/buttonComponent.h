// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// A button: shows its element's input state (default, hover, pressed, inactive) on the IMAGE
// element of `imageEntity` by tint or sprite, and re-fires the element's events (handlers take
// `ElementInputEvent*`) plus `click`, `hoverstart` / `hoverend` and `pressedstart` / `pressedend`.
// The image's own look is its DEFAULT, restored when the button is disabled or lets it go.
//
// DEVIATIONS: a null state sprite keeps the image's sprite (upstream assigns null); the tint fade
// runs on the engine's frame time, so it is deterministic under a fixed step.
//
#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "framework/destroyWatch.h"
#include "core/math/color.h"
#include "core/math/vector4.h"
#include "framework/components/component.h"

namespace visutwin::canvas
{
    class ElementComponent;
    class Entity;
    class Sprite;
    struct ElementInputEvent;

    /// How a button shows its state: by tint or by sprite change.
    enum class ButtonTransitionMode
    {
        Tint = 0,
        SpriteChange = 1
    };

    class ButtonComponent : public Component
    {
    public:
        enum class VisualState
        {
            Default,
            Hover,
            Pressed,
            Inactive
        };

        ButtonComponent(IComponentSystem* system, Entity* entity);
        ~ButtonComponent() override;

        /// Binds the entity's element: adding a component does not call onEnable here.
        void initializeComponentData() override { refreshBindings(); }
        void cloneFrom(const Component* source) override;
        void resolveClonedReferences(const Component* source, const CloneNodeMap& map) override;
        void onEnable() override;
        void onDisable() override;


        /// An inactive button shows its inactive state and fires no events. DEVIATION in name
        /// only (upstream's `active`): it must not hide Component::active().
        bool isActive() const { return _active; }
        void setActive(bool value);

        /// The entity whose IMAGE element shows the state; reads null once it is destroyed.
        Entity* imageEntity() const { return _imageEntity; }
        void setImageEntity(Entity* entity);

        /// The input area's reach beyond the element: left, bottom, right, top.
        const Vector4& hitPadding() const { return _hitPadding; }
        void setHitPadding(const Vector4& value) { _hitPadding = value; }

        ButtonTransitionMode transitionMode() const { return _transitionMode; }
        void setTransitionMode(ButtonTransitionMode value);

        /// Tints REPLACE the image's colour; alpha becomes its opacity.
        const Color& hoverTint() const { return _hoverTint; }
        void setHoverTint(const Color& value) { setTint(_hoverTint, value); }
        const Color& pressedTint() const { return _pressedTint; }
        void setPressedTint(const Color& value) { setTint(_pressedTint, value); }
        const Color& inactiveTint() const { return _inactiveTint; }
        void setInactiveTint(const Color& value) { setTint(_inactiveTint, value); }
        /// How long a tint change fades over, in MILLISECONDS; 0 is immediate.
        float fadeDuration() const { return _fadeDuration; }
        void setFadeDuration(const float value) { _fadeDuration = std::max(value, 0.0f); }

        const std::shared_ptr<Sprite>& hoverSprite() const { return _hoverSprite; }
        void setHoverSprite(std::shared_ptr<Sprite> value);
        int hoverSpriteFrame() const { return _hoverSpriteFrame; }
        void setHoverSpriteFrame(int value);
        const std::shared_ptr<Sprite>& pressedSprite() const { return _pressedSprite; }
        void setPressedSprite(std::shared_ptr<Sprite> value);
        int pressedSpriteFrame() const { return _pressedSpriteFrame; }
        void setPressedSpriteFrame(int value);
        const std::shared_ptr<Sprite>& inactiveSprite() const { return _inactiveSprite; }
        void setInactiveSprite(std::shared_ptr<Sprite> value);
        int inactiveSpriteFrame() const { return _inactiveSpriteFrame; }
        void setInactiveSpriteFrame(int value);

        VisualState visualState() const { return _visualState; }

        void update(float dt);
        /// Binds a newly added element (nothing fires `element:add`); called every update.
        void refreshBindings();

    private:
        void setTint(Color& tint, const Color& value);

        void bindHitElement();
        void unbindHitElement();
        void bindImageElement(ElementComponent* element);
        void unbindImageElement(bool resetVisual);
        void storeDefaultVisualState();

        void onHitEvent(const char* name, const EventArgs& args);
        void fireIfActive(const char* name, ElementInputEvent* event);

        void updateVisualState(bool force = false);
        void forceReapplyVisualState() { updateVisualState(true); }
        void resetToDefaultVisualState(ButtonTransitionMode mode);
        VisualState determineVisualState() const;
        void applySprite(const std::shared_ptr<Sprite>& sprite, int frame);
        void applyTint(const Color& tint);
        void applyTintImmediately(const Color& tint);
        void cancelTween() { _tween.reset(); }


        bool _active = true;
        Entity* _imageEntity = nullptr;
        DestroyWatch _imageEntityDestroyed;
        Vector4 _hitPadding = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
        ButtonTransitionMode _transitionMode = ButtonTransitionMode::Tint;
        Color _hoverTint = Color(0.75f, 0.75f, 0.75f, 1.0f);
        Color _pressedTint = Color(0.5f, 0.5f, 0.5f, 1.0f);
        Color _inactiveTint = Color(0.25f, 0.25f, 0.25f, 1.0f);
        float _fadeDuration = 0.0f;
        std::shared_ptr<Sprite> _hoverSprite;
        int _hoverSpriteFrame = 0;
        std::shared_ptr<Sprite> _pressedSprite;
        int _pressedSpriteFrame = 0;
        std::shared_ptr<Sprite> _inactiveSprite;
        int _inactiveSpriteFrame = 0;

        bool _isHovering = false;
        bool _isPressed = false;
        VisualState _visualState = VisualState::Default;

        Color _defaultTint = Color(1.0f, 1.0f, 1.0f, 1.0f);
        std::shared_ptr<Sprite> _defaultSprite;
        int _defaultSpriteFrame = 0;
        bool _isApplyingTint = false;
        bool _isApplyingSprite = false;

        struct Tween
        {
            float elapsed = 0.0f;   // milliseconds
            Color from;
            Color to;
        };
        std::optional<Tween> _tween;

        ElementComponent* _hitElement = nullptr;
        std::vector<EventHandlePtr> _hitHandles;
        ElementComponent* _imageElement = nullptr;
        std::vector<EventHandlePtr> _imageHandles;
    };
}

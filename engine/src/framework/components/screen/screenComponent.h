// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// A UI screen: the rectangle its elements are laid out in, projected to clip space (screen
// space) or onto a world plane. It is `resolution / scale` units across, origin TOP-LEFT with y
// UP. A screen-space screen's resolution is Engine::canvasSize() in window points.
//
#pragma once

#include <vector>

#include "core/math/matrix4.h"
#include "core/math/vector2.h"
#include "framework/components/component.h"

namespace visutwin::canvas
{
    class ElementComponent;

    /// How a screen scales its UI: not at all, or blended from the reference resolution.
    enum class ScreenScaleMode
    {
        None,
        Blend
    };

    class ScreenComponent : public Component
    {
    public:
        ScreenComponent(IComponentSystem* system, Entity* entity);
        ~ScreenComponent() override;

        /// Binds the elements below that have no screen yet.
        void initializeComponentData() override;
        void cloneFrom(const Component* source) override;


        /// Ignored by a screen-space screen, which follows the canvas.
        const Vector2& resolution() const { return _resolution; }
        void setResolution(const Vector2& value);

        /// With ScreenScaleMode::None it reads back as the resolution.
        const Vector2& referenceResolution() const;
        void setReferenceResolution(const Vector2& value);

        /// Blend is available only to a screen-space screen; a world-space one is None.
        ScreenScaleMode scaleMode() const { return _scaleMode; }
        void setScaleMode(ScreenScaleMode value);

        /// 0 scales by width only, 1 by height only; blended in log space.
        float scaleBlend() const { return _scaleBlend; }
        void setScaleBlend(float value);

        bool screenSpace() const { return _screenSpace; }
        void setScreenSpace(bool value);

        /// Draw-order priority of this screen's elements, 0-127.
        int priority() const { return _priority; }
        void setPriority(int value);

        float scale() const { return _scale; }
        const Matrix4& screenMatrix() const { return _screenMatrix; }

        void onCanvasResize(int width, int height);

        void bindElement(ElementComponent* element);
        void unbindElement(ElementComponent* element);
        const std::vector<ElementComponent*>& elements() const { return _elements; }

        /// Queued; the screen system resolves it once on its next update.
        void syncDrawOrder() { _drawOrderDirty = true; }
        bool drawOrderDirty() const { return _drawOrderDirty; }
        /// Numbers the elements depth-first from 1.
        void processDrawOrderSync();

    private:
        void updateScale();
        void calcProjectionMatrix();
        void dirtifyEntityLocal();
        void notifyElementsResized();
        Vector2 canvasResolution() const;


        Vector2 _resolution = Vector2(640.0f, 320.0f);
        Vector2 _referenceResolution = Vector2(640.0f, 320.0f);
        ScreenScaleMode _scaleMode = ScreenScaleMode::None;
        float _scale = 1.0f;
        float _scaleBlend = 0.5f;
        int _priority = 0;
        bool _screenSpace = false;
        Matrix4 _screenMatrix = Matrix4::identity();
        std::vector<ElementComponent*> _elements;
        bool _drawOrderDirty = true;
    };
}

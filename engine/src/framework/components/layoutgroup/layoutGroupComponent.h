// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.09.2026
//
// Lays out its entity's element children in rows or columns; it zeroes each child's anchors and
// sets its calculated size and local position, then fires `reflow` with the bounds (x, y, w, h).
//
// DEVIATION: reflows when its inputs differ, not on upstream's events (AGENTS.md, layout groups).
//
#pragma once

#include <cstdint>
#include <vector>

#include "core/math/vector2.h"
#include "core/math/vector4.h"
#include "framework/components/component.h"
#include "layoutCalculator.h"

namespace visutwin::canvas
{
    class LayoutGroupComponent : public Component
    {
    public:
        LayoutGroupComponent(IComponentSystem* system, Entity* entity);
        ~LayoutGroupComponent() override;

        void initializeComponentData() override {}
        void cloneFrom(const Component* source) override;
        void onDisable() override { _lastInputs.clear(); }


        Orientation orientation() const { return _options.orientation; }
        void setOrientation(const Orientation value) { _options.orientation = value; }
        bool reverseX() const { return _options.reverseX; }
        void setReverseX(const bool value) { _options.reverseX = value; }
        /// On by default: rows stack from the top.
        bool reverseY() const { return _options.reverseY; }
        void setReverseY(const bool value) { _options.reverseY = value; }
        /// Where the laid-out block sits: x 0 left to 1 right, y 0 bottom to 1 top. Default (0, 1).
        const Vector2& alignment() const { return _options.alignment; }
        void setAlignment(const Vector2& value) { _options.alignment = value; }
        /// Left, bottom, right, top.
        const Vector4& padding() const { return _options.padding; }
        void setPadding(const Vector4& value) { _options.padding = value; }
        const Vector2& spacing() const { return _options.spacing; }
        void setSpacing(const Vector2& value) { _options.spacing = value; }
        LayoutFitting widthFitting() const { return _options.widthFitting; }
        void setWidthFitting(const LayoutFitting value) { _options.widthFitting = value; }
        LayoutFitting heightFitting() const { return _options.heightFitting; }
        void setHeightFitting(const LayoutFitting value) { _options.heightFitting = value; }
        bool wrap() const { return _options.wrap; }
        void setWrap(const bool value) { _options.wrap = value; }

        void reflow();
        /// Reflows if an input changed since the last reflow; returns whether it did.
        bool reflowIfChanged();

    private:
        /// Everything a reflow reads, as bits (an exact compare, NaN included). Reuses `inputs`'
        /// capacity: it runs every update and must not allocate when nothing changed.
        void gatherInputs(std::vector<uint32_t>& inputs) const;

        LayoutOptions _options;
        std::vector<uint32_t> _lastInputs;
        // Scratch for the comparison; swapped with _lastInputs when they differ.
        std::vector<uint32_t> _currentInputs;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2026
//
// A connected, variable-width polyline.
#pragma once

#include <cstdint>
#include <vector>

#include "core/math/color.h"
#include "core/math/vector3.h"

namespace visutwin::canvas
{
    /// Butt caps stop exactly at the first and last points; square extends past them
    /// by half the width; round draws a half disc.
    enum class LineCap : uint32_t { Butt = 0, Square = 1, Round = 2 };

    /// Miter extends the edges until they meet, bevel connects them directly, round
    /// fills the corner with a disc.
    enum class LineJoin : uint32_t { Miter = 0, Bevel = 1, Round = 2 };

    /**
     * One polyline, its points in packed per-channel arrays. Belongs to at most one
     * WideLineRenderer; removing it keeps the data for another.
     */
    class WideLine
    {
    public:
        /**
         * Replaces all point data: the only call that can change the point count.
         *
         * @param positions Packed xyz, at least two points.
         * @param colors    Packed rgb, one per point or exactly one.
         * @param widths    One per point, or exactly one.
         */
        void setPoints(const std::vector<float>& positions,
                       const std::vector<float>& colors = {1.0f, 1.0f, 1.0f},
                       const std::vector<float>& widths = {1.0f});

        /// A uniform colour and width.
        void setPoints(const std::vector<Vector3>& positions, const Color& color, float width);

        /// Replace one channel and keep the others; the point count cannot change here (a mismatch is
        /// refused).
        void setPositions(const std::vector<float>& positions);
        void setColors(const std::vector<float>& colors);
        void setWidths(const std::vector<float>& widths);

        [[nodiscard]] size_t pointCount() const { return _positions.size() / 3; }
        [[nodiscard]] const std::vector<float>& positions() const { return _positions; }
        [[nodiscard]] const std::vector<float>& colors() const { return _colors; }
        [[nodiscard]] const std::vector<float>& widths() const { return _widths; }

        LineCap cap() const { return _cap; }
        void setCap(const LineCap value) { _cap = value; _dirty = true; }
        LineJoin join() const { return _join; }
        void setJoin(const LineJoin value) { _join = value; _dirty = true; }

        /// A closed line joins its last point back to its first, and has no caps.
        bool closed() const { return _closed; }
        void setClosed(const bool value) { _closed = value; _dirty = true; }

        /// Opacity of the whole line, blended only by a renderer with `setBlend(true)`.
        float opacity() const { return _opacity; }
        void setOpacity(const float value) { _opacity = value; _dirty = true; }

        /// In world units along the line; both zero draws a solid line.
        void setDash(float dashLength, float gapLength, float offset = 0.0f);
        float dashLength() const { return _dashLength; }
        float gapLength() const { return _gapLength; }
        float dashOffset() const { return _dashOffset; }

        /// One per pair of adjacent points, plus the closing one.
        [[nodiscard]] size_t segmentCount() const;

        [[nodiscard]] bool dirty() const { return _dirty; }
        void clearDirty() { _dirty = false; }

    private:
        std::vector<float> _positions;
        std::vector<float> _colors{1.0f, 1.0f, 1.0f};
        std::vector<float> _widths{1.0f};

        LineCap _cap = LineCap::Butt;
        LineJoin _join = LineJoin::Miter;
        bool _closed = false;
        float _opacity = 1.0f;
        float _dashLength = 0.0f;
        float _gapLength = 0.0f;
        float _dashOffset = 0.0f;
        bool _dirty = true;
    };
}

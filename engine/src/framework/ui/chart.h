// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.12.2026
//
// A 2D chart widget for the widget kit: lines, shaded areas and bars over a plot with axes,
// grid lines, tick labels, a legend and notes at data points. An original: upstream has no chart
// (its tool panels are DOM widgets outside the engine).
//
// Every series is one image element whose mesh (ElementComponent::setMesh) is rebuilt when its
// data or the plot changes. Strokes cross the kit's soft-edged line shape, so their edges are
// smooth without multisampling; the plot area is a mask, so data past the axis ranges is cut at
// the plot's edge. Retained like the other widgets: set the data once a frame, and the chart
// rebuilds what changed before the layout.
//
//   ui::Chart* speed = panel->chart({.height = 120.0f, .x = {.label = "s"}, .y = {.label = "cm/s"}});
//   ui::ChartSeries* body = speed->addLine("body", Color(0.3f, 0.85f, 0.4f, 1.0f), 2.0f);
//   ...each frame:
//   body->setData(times, speeds);
//   speed->setXRange(times.front(), times.back());
//
#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/math/color.h"
#include "core/math/vector2.h"
#include "framework/components/element/imageElementGeometry.h"
#include "framework/ui/widgets.h"

namespace visutwin::canvas::ui
{
    /// Where the legend goes: in a corner of the plot, below it, or nowhere. Its entries wrap
    /// onto more rows where the plot is too narrow for one.
    enum class ChartLegend
    {
        None,
        TopLeft,
        TopRight,
        BottomLeft,
        BottomRight,
        Below
    };

    struct ChartAxis
    {
        /// The unit or name: the x axis's right of its tick labels, the y axis's in the plot's
        /// top right corner.
        std::string label;
        double min = 0.0;
        double max = 1.0;
        bool tickLabels = true;
        bool grid = true;
    };

    struct ChartOptions
    {
        /// The whole widget's height: plot, tick labels and a legend below.
        float height = 140.0f;
        ChartAxis x;
        ChartAxis y;
        ChartLegend legend = ChartLegend::TopLeft;
    };

    enum class ChartSeriesKind
    {
        Line,
        Area,
        Bars
    };

    class Chart;

    /// One data series; the chart owns it. Points with a NaN y are gaps.
    class ChartSeries
    {
    public:
        [[nodiscard]] ChartSeriesKind kind() const { return _kind; }
        [[nodiscard]] const std::string& name() const { return _name; }

        /// The points: x and y pair up to the shorter of the two.
        void setData(std::span<const float> x, std::span<const float> y);
        /// An area between `lower` and `y` at each x (a band), instead of between the baseline and y.
        void setData(std::span<const float> x, std::span<const float> y, std::span<const float> lower);
        void clear();
        [[nodiscard]] size_t size() const { return _x.size(); }

        /// Where an area or bars start; 0 by default.
        void setBaseline(float baseline);
        /// The alpha is the series' opacity.
        void setColor(const Color& color);
        [[nodiscard]] const Color& color() const { return _color; }
        /// A line's width in screen units.
        void setLineWidth(float width);
        /// A bar's width in x units.
        void setBarWidth(float width);
        void setVisible(bool visible);
        [[nodiscard]] bool visible() const { return _visible; }
        /// Whether the legend lists it; a series with an empty name never shows there.
        void setInLegend(bool inLegend);
        /// The image element its mesh is drawn with; hidden while it has nothing to draw.
        [[nodiscard]] ElementComponent* element() const { return _element; }

    private:
        friend class Chart;
        ChartSeries(Chart& chart, ChartSeriesKind kind, std::string name, const Color& color);
        void changed();

        Chart& _chart;
        ChartSeriesKind _kind;
        std::string _name;
        Color _color;
        float _lineWidth = 1.5f;
        float _barWidth = 0.8f;
        float _baseline = 0.0f;
        bool _visible = true;
        bool _inLegend = true;
        bool _dirty = true;
        std::vector<float> _x;
        std::vector<float> _y;
        std::vector<float> _lower;
        ElementComponent* _element = nullptr;
    };

    class Chart : public Widget
    {
    public:
        ~Chart() override;

        ChartSeries* addLine(const std::string& name, const Color& color, float width = 1.5f);
        /// Shaded from the baseline (or a band's lower edge) to the data.
        ChartSeries* addArea(const std::string& name, const Color& color);
        ChartSeries* addBars(const std::string& name, const Color& color, float barWidth = 0.8f);
        /// The next colour of the theme's series colours, for a series given none.
        [[nodiscard]] Color nextColor() const;
        void clearSeries();
        [[nodiscard]] const std::vector<std::unique_ptr<ChartSeries>>& series() const { return _series; }

        void setXRange(double min, double max);
        void setYRange(double min, double max);
        /// The y range around every visible series' data in the x range, `margin` (a fraction
        /// of the span) above and below; unchanged when there is none.
        void fitY(double margin = 0.05);
        [[nodiscard]] const ChartAxis& xAxis() const { return _x; }
        [[nodiscard]] const ChartAxis& yAxis() const { return _y; }
        void setXLabel(const std::string& label);
        void setYLabel(const std::string& label);
        /// Ticks at `values` labelled `labels`, in place of the automatic ones; empty restores them.
        void setXTicks(std::vector<double> values, std::vector<std::string> labels = {});
        void setYTicks(std::vector<double> values, std::vector<std::string> labels = {});
        void setGrid(bool x, bool y);
        void setLegend(ChartLegend legend);
        void setHeight(float height);

        /// A note just above the data point (x, y); drawn only while that is in the plot. Notes
        /// are cheap to clear and add again each frame: their texts are kept for the next ones.
        void annotate(double x, double y, const std::string& text, const Color& color);
        void clearAnnotations();

        /// The point (x, y) in the plot, in screen units from its bottom left.
        [[nodiscard]] Vector2 toPlot(double x, double y) const;
        /// The plot area's size in screen units, as last laid out.
        [[nodiscard]] Vector2 plotSize() const { return _plotSize; }

    private:
        friend class Container;
        friend class ChartSeries;

        struct Tick
        {
            double value;
            std::string label;
        };

        struct Note
        {
            double x;
            double y;
            std::string text;
            Color color;
        };

        Chart(WidgetKit& kit, Entity* parent, bool inRow, const ChartOptions& options);
        void sync() override;
        ChartSeries* add(ChartSeriesKind kind, const std::string& name, const Color& color);
        void layout(float width);
        void buildSeries(ChartSeries& series) const;
        void buildGrid();
        void buildLegend();
        void placeNotes();
        /// A text element from `pool`, the first `used` of which are taken; hidden past those.
        ElementComponent* pooledText(std::vector<ElementComponent*>& pool, size_t index, Entity* parent);
        static void hideFrom(std::vector<ElementComponent*>& pool, size_t used);
        [[nodiscard]] std::vector<Tick> ticks(const ChartAxis& axis, const std::vector<Tick>& custom,
                                              float length, float spacing) const;

        float _height;
        ChartAxis _x;
        ChartAxis _y;
        ChartLegend _legend;
        std::vector<Tick> _customX;
        std::vector<Tick> _customY;
        std::vector<std::unique_ptr<ChartSeries>> _series;
        std::vector<Note> _notes;

        ElementComponent* _plot = nullptr;
        ElementComponent* _clip = nullptr;
        ElementComponent* _grid = nullptr;
        ElementComponent* _legendFrame = nullptr;
        ElementComponent* _xLabel = nullptr;
        ElementComponent* _yLabel = nullptr;
        std::vector<ElementComponent*> _xTickTexts;
        std::vector<ElementComponent*> _yTickTexts;
        std::vector<ElementComponent*> _legendSwatches;
        std::vector<ElementComponent*> _legendTexts;
        std::vector<ElementComponent*> _noteTexts;

        Vector2 _plotSize;
        float _laidOutWidth = -1.0f;
        bool _layoutDirty = true;
        bool _legendDirty = true;
        bool _notesDirty = true;
        /// The rows a legend below the plot took last, which the layout leaves room for.
        int _legendRows = 1;
    };

    // ---- The pure parts, for tests ----------------------------------------------------------

    /// Round values from `min` to `max`, about `count` of them, a step of 1, 2 or 5 times a power
    /// of ten apart.
    [[nodiscard]] std::vector<double> niceTicks(double min, double max, int count);
    /// The step niceTicks would take.
    [[nodiscard]] double niceStep(double span, int count);
    /// `value` with as many decimals as `step` needs.
    [[nodiscard]] std::string formatTick(double value, double step);

    /// Where the stroke and fill texels are: u across the kit's line shape, v at its centre row.
    struct ChartUv
    {
        float u = 0.5f;
        /// The v of the stroke's two edges, and of its solid middle.
        float v0 = 0.0f;
        float v1 = 1.0f;
        float solid = 0.5f;
    };

    /// A polyline stroke `width` wide (its quads twice that, their outer halves the fade), one
    /// quad a segment; NaN points break it. Points are in screen units.
    void appendStroke(ImageGeometry& geometry, std::span<const Vector2> points, float width, const ChartUv& uv);
    /// A quad with the solid texel.
    void appendQuad(ImageGeometry& geometry, const Vector2& a, const Vector2& b, const Vector2& c, const Vector2& d,
                    const ChartUv& uv);
}

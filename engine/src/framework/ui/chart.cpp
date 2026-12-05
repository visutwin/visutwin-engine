// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.12.2026
//
#include "chart.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include "core/math/vector3.h"
#include "core/math/vector4.h"
#include "framework/entity.h"
#include "platform/graphics/texture.h"

namespace visutwin::canvas::ui
{
    namespace
    {
        /// Between the tick labels and the plot, and around the legend's entries.
        constexpr float kGap = 3.0f;
        constexpr float kLegendPad = 5.0f;
        constexpr float kSwatchWidth = 12.0f;

        void destroyElement(ElementComponent*& element)
        {
            if (!element) {
                return;
            }
            Entity* entity = element->entity();
            element = nullptr;
            if (GraphNode* parent = entity->parent()) {
                // The returned ownership frees it here.
                const std::unique_ptr<GraphNode> owned = parent->removeChild(entity);
            } else {
                entity->destroy();
            }
        }

        void setShown(ElementComponent* element, const bool shown)
        {
            if (element && element->entity()->enabledLocal() != shown) {
                element->entity()->setEnabled(shown);
            }
        }

        void setSize(ElementComponent* element, const float width, const float height)
        {
            if (std::abs(element->width() - width) > 0.01f) {
                element->setWidth(width);
            }
            if (std::abs(element->height() - height) > 0.01f) {
                element->setHeight(height);
            }
        }

        /// The colour without its alpha, and the alpha as the element's opacity.
        void paint(ElementComponent* element, const Color& color)
        {
            element->setColor(Color(color.r, color.g, color.b, 1.0f));
            element->setOpacity(color.a);
        }

        void setTextIfChanged(ElementComponent* text, const std::string& value)
        {
            if (text->text() != value) {
                text->setText(value);
            }
        }

        float textWidthOf(const ElementComponent* text)
        {
            return text && text->fontResource() ? text->textWidth() : 0.0f;
        }

        bool finite(const float value) { return std::isfinite(value); }
    }

    // ---- The pure parts ---------------------------------------------------------------------

    double niceStep(const double span, const int count)
    {
        if (!(span > 0.0) || !std::isfinite(span)) {
            return 1.0;
        }
        const double rough = span / std::max(count, 1);
        const double power = std::pow(10.0, std::floor(std::log10(rough)));
        const double fraction = rough / power;
        const double nice = fraction < 1.5 ? 1.0 : fraction < 3.0 ? 2.0 : fraction < 7.0 ? 5.0 : 10.0;
        return nice * power;
    }

    std::vector<double> niceTicks(const double min, const double max, const int count)
    {
        std::vector<double> ticks;
        if (!(max > min) || !std::isfinite(min) || !std::isfinite(max)) {
            return ticks;
        }
        const double step = niceStep(max - min, count);
        // A little slack, so an end that is a tick up to rounding stays one.
        const double slack = step * 1e-6;
        for (double tick = std::ceil((min - slack) / step) * step; tick <= max + slack; tick += step) {
            // Snapped to the step, so a tick that should be 0 is not 1e-17.
            ticks.push_back(std::round(tick / step) * step);
            if (ticks.size() > 1000) {
                break;
            }
        }
        return ticks;
    }

    std::string formatTick(const double value, const double step)
    {
        const int decimals = step > 0.0 && std::isfinite(step)
            ? std::clamp(static_cast<int>(-std::floor(std::log10(step) + 1e-9)), 0, 9) : 0;
        char text[48];
        std::snprintf(text, sizeof(text), "%.*f", decimals, value == 0.0 ? 0.0 : value);   // no "-0"
        return text;
    }

    void appendQuad(ImageGeometry& geometry, const Vector2& a, const Vector2& b, const Vector2& c, const Vector2& d,
                    const ChartUv& uv)
    {
        const auto base = static_cast<uint32_t>(geometry.vertices.size());
        for (const Vector2& p : {a, b, c, d}) {
            geometry.vertices.push_back({p.x, p.y, uv.u, uv.solid});
        }
        geometry.indices.insert(geometry.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }

    void appendStroke(ImageGeometry& geometry, const std::span<const Vector2> points, const float width,
                      const ChartUv& uv)
    {
        const float half = std::max(width, 0.5f);
        // Each end reaches half a width on, so a joint between two segments has no notch.
        const float reach = half * 0.5f;
        for (size_t i = 1; i < points.size(); ++i) {
            const Vector2& a = points[i - 1];
            const Vector2& b = points[i];
            if (!finite(a.x) || !finite(a.y) || !finite(b.x) || !finite(b.y)) {
                continue;
            }
            const float dx = b.x - a.x;
            const float dy = b.y - a.y;
            const float length = std::hypot(dx, dy);
            if (length < 1e-6f) {
                continue;
            }
            const float ux = dx / length;
            const float uy = dy / length;
            const float nx = -uy * half;
            const float ny = ux * half;
            const float ax = a.x - ux * reach;
            const float ay = a.y - uy * reach;
            const float bx = b.x + ux * reach;
            const float by = b.y + uy * reach;
            const auto base = static_cast<uint32_t>(geometry.vertices.size());
            geometry.vertices.push_back({ax + nx, ay + ny, uv.u, uv.v0});
            geometry.vertices.push_back({ax - nx, ay - ny, uv.u, uv.v1});
            geometry.vertices.push_back({bx - nx, by - ny, uv.u, uv.v1});
            geometry.vertices.push_back({bx + nx, by + ny, uv.u, uv.v0});
            geometry.indices.insert(geometry.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
    }

    // ---- ChartSeries ------------------------------------------------------------------------

    ChartSeries::ChartSeries(Chart& chart, const ChartSeriesKind kind, std::string name, const Color& color)
        : _chart(chart), _kind(kind), _name(std::move(name)), _color(color)
    {
    }

    void ChartSeries::changed()
    {
        _dirty = true;
    }

    void ChartSeries::setData(const std::span<const float> x, const std::span<const float> y)
    {
        const size_t n = std::min(x.size(), y.size());
        _x.assign(x.begin(), x.begin() + static_cast<std::ptrdiff_t>(n));
        _y.assign(y.begin(), y.begin() + static_cast<std::ptrdiff_t>(n));
        _lower.clear();
        changed();
    }

    void ChartSeries::setData(const std::span<const float> x, const std::span<const float> y,
                              const std::span<const float> lower)
    {
        const size_t n = std::min({x.size(), y.size(), lower.size()});
        _x.assign(x.begin(), x.begin() + static_cast<std::ptrdiff_t>(n));
        _y.assign(y.begin(), y.begin() + static_cast<std::ptrdiff_t>(n));
        _lower.assign(lower.begin(), lower.begin() + static_cast<std::ptrdiff_t>(n));
        changed();
    }

    void ChartSeries::clear()
    {
        _x.clear();
        _y.clear();
        _lower.clear();
        changed();
    }

    void ChartSeries::setBaseline(const float baseline)
    {
        if (baseline != _baseline) {
            _baseline = baseline;
            changed();
        }
    }

    void ChartSeries::setColor(const Color& color)
    {
        _color = color;
        if (_element) {
            paint(_element, color);
        }
        _chart._legendDirty = true;
    }

    void ChartSeries::setLineWidth(const float width)
    {
        if (width != _lineWidth) {
            _lineWidth = width;
            changed();
        }
    }

    void ChartSeries::setBarWidth(const float width)
    {
        if (width != _barWidth) {
            _barWidth = width;
            changed();
        }
    }

    void ChartSeries::setVisible(const bool visible)
    {
        if (visible != _visible) {
            _visible = visible;
            changed();
            _chart._legendDirty = true;
        }
    }

    void ChartSeries::setInLegend(const bool inLegend)
    {
        if (inLegend != _inLegend) {
            _inLegend = inLegend;
            _chart._legendDirty = true;
        }
    }

    // ---- Chart ------------------------------------------------------------------------------

    Chart::Chart(WidgetKit& kit, Entity* parent, const bool inRow, const ChartOptions& options)
        : Widget(kit, nullptr), _height(options.height), _x(options.x), _y(options.y), _legend(options.legend)
    {
        const Theme& theme = kit.theme();
        _element = makeElement(parent, "chart", ElementType::Group, inRow ? theme.panelWidth : 0.0f, _height);
        _destroyHandle = _element->entity()->on("destroy", [this]() {
            _element = nullptr;
            for (const auto& series : _series) {
                series->_element = nullptr;
            }
        });

        _plot = makeElement(_element->entity(), "plot", ElementType::Image, 0.0f, 0.0f);
        paint(_plot, Color(theme.plotBackground.r, theme.plotBackground.g, theme.plotBackground.b,
                           theme.plotOpacity));
        // The mask cuts what lies past the axis ranges at the plot's edge.
        _clip = makeElement(_plot->entity(), "clip", ElementType::Image, 0.0f, 0.0f);
        _clip->setMask(true);
        _grid = makeElement(_clip->entity(), "grid", ElementType::Image, 0.0f, 0.0f);
        _grid->setTexture(kit.shapeTexture());
        paint(_grid, theme.grid);

        _yLabel = makeText(_plot->entity(), _y.label);
        _yLabel->setFontSize(theme.chartFontSize);
        _yLabel->setColor(theme.mutedText);
        _yLabel->setPivot(Vector2(1.0f, 1.0f));
        _xLabel = makeText(_element->entity(), _x.label);
        _xLabel->setFontSize(theme.chartFontSize);
        _xLabel->setColor(theme.mutedText);
        _xLabel->setPivot(Vector2(1.0f, 1.0f));

        _legendFrame = makeElement(_element->entity(), "legend", ElementType::Image, 0.0f, 0.0f);
        _legendFrame->setSprite(kit.sprite(WidgetShape::Rounded));
        paint(_legendFrame, Color(theme.plotBackground.r, theme.plotBackground.g, theme.plotBackground.b, 0.8f));
        setShown(_legendFrame, false);
    }

    Chart::~Chart() = default;

    Color Chart::nextColor() const
    {
        const auto& colors = _kit.theme().seriesColors;
        return colors[_series.size() % colors.size()];
    }

    ChartSeries* Chart::add(const ChartSeriesKind kind, const std::string& name, const Color& color)
    {
        if (!_element) {
            return nullptr;
        }
        auto series = std::unique_ptr<ChartSeries>(new ChartSeries(*this, kind, name, color));
        series->_element = makeElement(_clip->entity(), "series", ElementType::Image, _plotSize.x, _plotSize.y);
        series->_element->setTexture(_kit.shapeTexture());
        paint(series->_element, color);
        setShown(series->_element, false);
        _series.push_back(std::move(series));
        _legendDirty = true;
        return _series.back().get();
    }

    ChartSeries* Chart::addLine(const std::string& name, const Color& color, const float width)
    {
        ChartSeries* series = add(ChartSeriesKind::Line, name, color);
        if (series) {
            series->_lineWidth = width;
        }
        return series;
    }

    ChartSeries* Chart::addArea(const std::string& name, const Color& color)
    {
        return add(ChartSeriesKind::Area, name, color);
    }

    ChartSeries* Chart::addBars(const std::string& name, const Color& color, const float barWidth)
    {
        ChartSeries* series = add(ChartSeriesKind::Bars, name, color);
        if (series) {
            series->_barWidth = barWidth;
        }
        return series;
    }

    void Chart::clearSeries()
    {
        for (auto& series : _series) {
            if (_element) {
                destroyElement(series->_element);
            }
        }
        _series.clear();
        _legendDirty = true;
    }

    void Chart::setXRange(const double min, const double max)
    {
        if (min != _x.min || max != _x.max) {
            _x.min = min;
            _x.max = max;
            _layoutDirty = true;
        }
    }

    void Chart::setYRange(const double min, const double max)
    {
        if (min != _y.min || max != _y.max) {
            _y.min = min;
            _y.max = max;
            _layoutDirty = true;
        }
    }

    void Chart::fitY(const double margin)
    {
        double low = std::numeric_limits<double>::infinity();
        double high = -low;
        const auto take = [&](const float value) {
            if (finite(value)) {
                low = std::min(low, static_cast<double>(value));
                high = std::max(high, static_cast<double>(value));
            }
        };
        const double xLow = std::min(_x.min, _x.max);
        const double xHigh = std::max(_x.min, _x.max);
        for (const auto& series : _series) {
            if (!series->_visible) {
                continue;
            }
            for (size_t i = 0; i < series->_x.size(); ++i) {
                const double x = series->_x[i];
                if (x < xLow || x > xHigh) {
                    continue;
                }
                take(series->_y[i]);
                if (!series->_lower.empty()) {
                    take(series->_lower[i]);
                } else if (series->_kind != ChartSeriesKind::Line) {
                    take(series->_baseline);
                }
            }
        }
        if (!(high >= low)) {
            return;
        }
        const double pad = high > low ? (high - low) * margin : std::max(std::abs(high) * 0.1, 1.0);
        setYRange(low - pad, high + pad);
    }

    void Chart::setXLabel(const std::string& label)
    {
        if (label != _x.label) {
            _x.label = label;
            _layoutDirty = true;
        }
    }

    void Chart::setYLabel(const std::string& label)
    {
        if (label != _y.label) {
            _y.label = label;
            _layoutDirty = true;
        }
    }

    namespace
    {
        template <typename Tick>
        std::vector<Tick> customTicks(const std::vector<double>& values, const std::vector<std::string>& labels)
        {
            std::vector<Tick> ticks;
            const double step = values.size() > 1 ? std::abs(values[1] - values[0]) : 1.0;
            for (size_t i = 0; i < values.size(); ++i) {
                ticks.push_back({values[i], i < labels.size() ? labels[i] : formatTick(values[i], step)});
            }
            return ticks;
        }
    }

    void Chart::setXTicks(std::vector<double> values, std::vector<std::string> labels)
    {
        _customX = customTicks<Tick>(values, labels);
        _layoutDirty = true;
    }

    void Chart::setYTicks(std::vector<double> values, std::vector<std::string> labels)
    {
        _customY = customTicks<Tick>(values, labels);
        _layoutDirty = true;
    }

    void Chart::setGrid(const bool x, const bool y)
    {
        if (x != _x.grid || y != _y.grid) {
            _x.grid = x;
            _y.grid = y;
            _layoutDirty = true;
        }
    }

    void Chart::setLegend(const ChartLegend legend)
    {
        if (legend != _legend) {
            _legend = legend;
            _layoutDirty = true;
        }
    }

    void Chart::setHeight(const float height)
    {
        if (_element && height != _height) {
            _height = height;
            _element->setHeight(height);
            _layoutDirty = true;
        }
    }

    void Chart::annotate(const double x, const double y, const std::string& text, const Color& color)
    {
        _notes.push_back({x, y, text, color});
        _notesDirty = true;
    }

    void Chart::clearAnnotations()
    {
        if (!_notes.empty()) {
            _notes.clear();
            _notesDirty = true;
        }
    }

    Vector2 Chart::toPlot(const double x, const double y) const
    {
        const double xSpan = _x.max - _x.min;
        const double ySpan = _y.max - _y.min;
        const double fx = xSpan != 0.0 ? (x - _x.min) / xSpan : 0.5;
        const double fy = ySpan != 0.0 ? (y - _y.min) / ySpan : 0.5;
        return Vector2(static_cast<float>(fx * _plotSize.x), static_cast<float>(fy * _plotSize.y));
    }

    std::vector<Chart::Tick> Chart::ticks(const ChartAxis& axis, const std::vector<Tick>& custom, const float length,
                                          const float spacing) const
    {
        const double low = std::min(axis.min, axis.max);
        const double high = std::max(axis.min, axis.max);
        std::vector<Tick> result;
        if (!custom.empty()) {
            for (const Tick& tick : custom) {
                if (tick.value >= low && tick.value <= high) {
                    result.push_back(tick);
                }
            }
            return result;
        }
        const int count = std::max(2, static_cast<int>(length / spacing));
        const double step = niceStep(high - low, count);
        for (const double value : niceTicks(low, high, count)) {
            result.push_back({value, formatTick(value, step)});
        }
        return result;
    }

    ElementComponent* Chart::pooledText(std::vector<ElementComponent*>& pool, const size_t index, Entity* parent)
    {
        while (pool.size() <= index) {
            ElementComponent* text = makeText(parent, "");
            text->setFontSize(_kit.theme().chartFontSize);
            text->setColor(_kit.theme().mutedText);
            pool.push_back(text);
        }
        setShown(pool[index], true);
        return pool[index];
    }

    void Chart::hideFrom(std::vector<ElementComponent*>& pool, const size_t used)
    {
        for (size_t i = used; i < pool.size(); ++i) {
            setShown(pool[i], false);
        }
    }

    void Chart::layout(const float width)
    {
        const Theme& theme = _kit.theme();
        const auto fontSize = static_cast<float>(theme.chartFontSize);
        const bool xRow = _x.tickLabels || !_x.label.empty();
        const float legendRow = _legend == ChartLegend::Below
            ? static_cast<float>(_legendRows) * (fontSize + 4.0f) + 2.0f * kLegendPad - 4.0f + kGap : 0.0f;
        const float bottom = (xRow ? fontSize + kGap : 0.0f) + legendRow;
        // Half a tick label above the plot, so the top one is not cut.
        const float top = _y.tickLabels ? fontSize * 0.5f : 0.0f;
        const float plotHeight = std::max(_height - bottom - top, 1.0f);

        // The y tick labels first: their widest sets how far in the plot starts.
        _plotSize = Vector2(1.0f, plotHeight);
        const std::vector<Tick> yTicks = ticks(_y, _customY, plotHeight, fontSize * 2.2f);
        float left = 0.0f;
        size_t used = 0;
        if (_y.tickLabels) {
            for (const Tick& tick : yTicks) {
                ElementComponent* text = pooledText(_yTickTexts, used++, _element->entity());
                setTextIfChanged(text, tick.label);
                text->setPivot(Vector2(1.0f, 0.5f));
                left = std::max(left, textWidthOf(text));
            }
            left += kGap + 1.0f;
        }
        hideFrom(_yTickTexts, used);
        const float plotWidth = std::max(width - left - 1.0f, 1.0f);
        _plotSize = Vector2(plotWidth, plotHeight);

        for (size_t i = 0; i < used; ++i) {
            const float y = bottom + toPlot(0.0, yTicks[i].value).y;
            _yTickTexts[i]->entity()->setLocalPosition(left - kGap, y, 0.0f);
        }

        _plot->entity()->setLocalPosition(left, bottom, 0.0f);
        setSize(_plot, plotWidth, plotHeight);
        setSize(_clip, plotWidth, plotHeight);
        setSize(_grid, plotWidth, plotHeight);
        for (const auto& series : _series) {
            setSize(series->_element, plotWidth, plotHeight);
            series->_dirty = true;
        }

        setTextIfChanged(_yLabel, _y.label);
        setShown(_yLabel, !_y.label.empty());
        _yLabel->entity()->setLocalPosition(plotWidth - kGap, plotHeight - 1.0f, 0.0f);

        // The x tick labels under the plot, each skipped where it would overlap the one before
        // or the axis label at the right end.
        setTextIfChanged(_xLabel, _x.label);
        setShown(_xLabel, !_x.label.empty());
        const float xLabelLeft = _x.label.empty() ? width : left + plotWidth - textWidthOf(_xLabel) - 2.0f * kGap;
        const float textY = bottom - 1.0f;
        _xLabel->entity()->setLocalPosition(left + plotWidth, textY, 0.0f);
        const std::vector<Tick> xTicks = ticks(_x, _customX, plotWidth, fontSize * 5.0f);
        used = 0;
        if (_x.tickLabels) {
            float previousRight = -1e9f;
            for (const Tick& tick : xTicks) {
                ElementComponent* text = pooledText(_xTickTexts, used, _element->entity());
                setTextIfChanged(text, tick.label);
                text->setPivot(Vector2(0.5f, 1.0f));
                const float x = left + toPlot(tick.value, 0.0).x;
                const float half = textWidthOf(text) * 0.5f;
                if (x - half < previousRight + kGap || x + half > xLabelLeft) {
                    setShown(text, false);
                    continue;
                }
                text->entity()->setLocalPosition(x, textY, 0.0f);
                previousRight = x + half;
                ++used;
            }
        }
        hideFrom(_xTickTexts, used);

        buildGrid();
        _legendDirty = true;
        _notesDirty = true;
    }

    void Chart::buildGrid()
    {
        const ChartUv uv = [&] {
            ChartUv result;
            const Texture* texture = _kit.shapeTexture();
            const Vector4 rect = widgetShapeRect(WidgetShape::Line);
            if (texture && texture->width() > 0) {
                result.u = (rect.getX() + rect.getZ() * 0.5f) / static_cast<float>(texture->width());
            }
            return result;
        }();
        ImageGeometry geometry;
        const auto line = [&](const float x0, const float y0, const float x1, const float y1) {
            appendQuad(geometry, Vector2(x0, y0), Vector2(x1, y0), Vector2(x1, y1), Vector2(x0, y1), uv);
        };
        if (_x.grid) {
            for (const Tick& tick : ticks(_x, _customX, _plotSize.x, _kit.theme().chartFontSize * 5.0f)) {
                const float x = toPlot(tick.value, 0.0).x;
                line(x - 0.5f, 0.0f, x + 0.5f, _plotSize.y);
            }
        }
        if (_y.grid) {
            for (const Tick& tick : ticks(_y, _customY, _plotSize.y, _kit.theme().chartFontSize * 2.2f)) {
                const float y = toPlot(0.0, tick.value).y;
                line(0.0f, y - 0.5f, _plotSize.x, y + 0.5f);
            }
        }
        const bool any = !geometry.vertices.empty();
        _grid->setMesh(std::move(geometry));
        // An empty mesh would draw the element's quad.
        setShown(_grid, any);
    }

    void Chart::buildSeries(ChartSeries& series) const
    {
        ChartUv uv;
        if (const Texture* texture = _kit.shapeTexture(); texture && texture->width() > 0) {
            const Vector4 rect = widgetShapeRect(WidgetShape::Line);
            uv.u = (rect.getX() + rect.getZ() * 0.5f) / static_cast<float>(texture->width());
        }
        ImageGeometry geometry;
        const size_t n = series._x.size();
        if (series._visible && n > 0) {
            switch (series._kind) {
            case ChartSeriesKind::Line: {
                std::vector<Vector2> points;
                points.reserve(n);
                for (size_t i = 0; i < n; ++i) {
                    points.push_back(finite(series._y[i]) && finite(series._x[i])
                        ? toPlot(series._x[i], series._y[i])
                        : Vector2(std::numeric_limits<float>::quiet_NaN(), 0.0f));
                }
                appendStroke(geometry, points, series._lineWidth, uv);
                break;
            }
            case ChartSeriesKind::Area:
                for (size_t i = 1; i < n; ++i) {
                    const float lowA = series._lower.empty() ? series._baseline : series._lower[i - 1];
                    const float lowB = series._lower.empty() ? series._baseline : series._lower[i];
                    if (!finite(series._x[i - 1]) || !finite(series._x[i]) || !finite(series._y[i - 1]) ||
                        !finite(series._y[i]) || !finite(lowA) || !finite(lowB)) {
                        continue;
                    }
                    appendQuad(geometry, toPlot(series._x[i - 1], lowA), toPlot(series._x[i], lowB),
                               toPlot(series._x[i], series._y[i]), toPlot(series._x[i - 1], series._y[i - 1]), uv);
                }
                break;
            case ChartSeriesKind::Bars: {
                const double half = series._barWidth * 0.5;
                for (size_t i = 0; i < n; ++i) {
                    if (!finite(series._x[i]) || !finite(series._y[i])) {
                        continue;
                    }
                    const Vector2 a = toPlot(series._x[i] - half, series._baseline);
                    const Vector2 b = toPlot(series._x[i] + half, series._y[i]);
                    appendQuad(geometry, a, Vector2(b.x, a.y), b, Vector2(a.x, b.y), uv);
                }
                break;
            }
            }
        }
        const bool any = !geometry.vertices.empty();
        series._element->setMesh(std::move(geometry));
        setShown(series._element, any);
    }

    void Chart::buildLegend()
    {
        const Theme& theme = _kit.theme();
        const auto fontSize = static_cast<float>(theme.chartFontSize);
        const float rowHeight = fontSize + 4.0f;
        // Entries wrap onto new rows at this width: the plot's, less the corner inset.
        const Vector3 plot = _plot->entity()->localPosition();
        const float inset = 4.0f;
        const float maxWidth = _legend == ChartLegend::Below ? std::max(_laidOutWidth - plot.getX(), 1.0f)
                                                             : std::max(_plotSize.x - 2.0f * inset, 1.0f);
        struct Entry
        {
            float x;
            int row;
        };
        std::vector<Entry> entries;
        size_t used = 0;
        float x = kLegendPad;
        float width = 0.0f;
        int row = 0;
        if (_legend != ChartLegend::None) {
            for (const auto& series : _series) {
                if (!series->_visible || !series->_inLegend || series->_name.empty()) {
                    continue;
                }
                while (_legendSwatches.size() <= used) {
                    _legendSwatches.push_back(makeElement(_legendFrame->entity(), "swatch", ElementType::Image,
                                                          kSwatchWidth, 3.0f));
                }
                ElementComponent* swatch = _legendSwatches[used];
                setShown(swatch, true);
                const float swatchHeight = series->_kind == ChartSeriesKind::Line
                    ? std::clamp(series->_lineWidth, 1.5f, 4.0f) : fontSize * 0.6f;
                setSize(swatch, kSwatchWidth, swatchHeight);
                paint(swatch, Color(series->_color.r, series->_color.g, series->_color.b,
                                    std::max(series->_color.a, 0.6f)));

                ElementComponent* text = pooledText(_legendTexts, used, _legendFrame->entity());
                text->setColor(theme.text);
                setTextIfChanged(text, series->_name);
                text->setPivot(Vector2(0.0f, 0.5f));

                const float entryWidth = kSwatchWidth + kGap + textWidthOf(text);
                if (x > kLegendPad && x + entryWidth + kLegendPad > maxWidth) {
                    ++row;
                    x = kLegendPad;
                }
                entries.push_back({x, row});
                x += entryWidth + 2.0f * kLegendPad;
                width = std::max(width, x - kLegendPad);
                ++used;
            }
        }
        for (size_t i = used; i < _legendSwatches.size(); ++i) {
            setShown(_legendSwatches[i], false);
        }
        hideFrom(_legendTexts, used);
        setShown(_legendFrame, used > 0);
        const int rows = used > 0 ? row + 1 : 1;
        if (_legend == ChartLegend::Below && rows != _legendRows) {
            // The rows below the plot are part of its layout: lay out again with these.
            _legendRows = rows;
            _layoutDirty = true;
        }
        if (used == 0) {
            return;
        }

        const float height = static_cast<float>(rows) * rowHeight + 2.0f * kLegendPad - 4.0f;
        for (size_t i = 0; i < used; ++i) {
            const float centre = height - kLegendPad - fontSize * 0.5f - static_cast<float>(entries[i].row) * rowHeight;
            ElementComponent* swatch = _legendSwatches[i];
            swatch->entity()->setLocalPosition(entries[i].x, centre - swatch->height() * 0.5f, 0.0f);
            _legendTexts[i]->entity()->setLocalPosition(entries[i].x + kSwatchWidth + kGap, centre, 0.0f);
        }
        setSize(_legendFrame, width, height);
        float lx = plot.getX() + inset;
        float ly = plot.getY() + _plotSize.y - inset - height;
        switch (_legend) {
        case ChartLegend::TopRight:
            lx = plot.getX() + _plotSize.x - inset - width;
            break;
        case ChartLegend::BottomLeft:
            ly = plot.getY() + inset;
            break;
        case ChartLegend::BottomRight:
            lx = plot.getX() + _plotSize.x - inset - width;
            ly = plot.getY() + inset;
            break;
        case ChartLegend::Below:
            lx = plot.getX();
            ly = 0.0f;
            break;
        default:
            break;
        }
        _legendFrame->entity()->setLocalPosition(lx, ly, 0.0f);
    }

    void Chart::placeNotes()
    {
        size_t used = 0;
        for (const Note& note : _notes) {
            const Vector2 at = toPlot(note.x, note.y);
            if (at.x < 0.0f || at.x > _plotSize.x || at.y < 0.0f || at.y > _plotSize.y) {
                continue;
            }
            ElementComponent* text = pooledText(_noteTexts, used++, _plot->entity());
            setTextIfChanged(text, note.text);
            text->setColor(note.color);
            text->setPivot(Vector2(0.5f, 0.0f));
            text->entity()->setLocalPosition(at.x, at.y + kGap, 0.0f);
        }
        hideFrom(_noteTexts, used);
    }

    void Chart::sync()
    {
        if (!_element) {
            return;
        }
        const float width = _element->calculatedWidth();
        if (width <= 1.0f) {
            // Not laid out yet: the column gives the width in the layout after this.
            return;
        }
        if (_layoutDirty || std::abs(width - _laidOutWidth) > 0.5f) {
            layout(width);
            _laidOutWidth = width;
            _layoutDirty = false;
        }
        for (const auto& series : _series) {
            if (series->_dirty) {
                buildSeries(*series);
                series->_dirty = false;
            }
        }
        if (_legendDirty) {
            buildLegend();
            _legendDirty = false;
        }
        if (_notesDirty) {
            placeNotes();
            _notesDirty = false;
        }
    }
}

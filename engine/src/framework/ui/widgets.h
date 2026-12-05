// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.12.2026
//
// The widget kit: panels of labels, buttons, checkboxes, radio groups, sliders, progress bars,
// separators, rows, tables, status dots, images and charts (chart.h), built from elements,
// buttons, scrollbars and layout groups. Retained: a widget is made once and changed through its
// setters; a setter never fires the widget's own callback, only the user does.
//
// A panel lays its widgets out in a column; a row lays them side by side ("same line"); a table's
// cells are columns of equal width. The kit sizes everything once a frame, before the layout
// groups reflow, so a text change shows in the same frame.
//
// Needs the screen, element, button, scrollbar, layout group and layout child systems and an
// ElementInput (WidgetKit::registerSystems). A panel stops the presses and wheel turns that land on
// it, so the engine's mouse and touch devices never see them; Engine::pointerOverUi() says
// whether the pointer is over any element that takes input.
//
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/eventHandler.h"
#include "core/math/color.h"
#include "core/math/vector2.h"
#include "framework/components/element/elementComponent.h"
#include "framework/components/layoutgroup/layoutCalculator.h"
#include "framework/ui/theme.h"
#include "framework/ui/widgetAtlas.h"

namespace visutwin::canvas
{
    struct AppOptions;
    class ButtonComponent;
    class Engine;
    class Entity;
    class LayoutGroupComponent;
    class ScreenComponent;
    class Texture;
}

namespace visutwin::canvas::ui
{
    class Container;
    class Panel;
    class WidgetKit;

    class Widget
    {
    public:
        virtual ~Widget();

        Widget(const Widget&) = delete;
        Widget& operator=(const Widget&) = delete;

        /// The widget's outermost element; null once its entity is destroyed.
        [[nodiscard]] ElementComponent* element() const { return _element; }
        [[nodiscard]] Entity* entity() const;

        /// A hidden widget takes no space in its column or row.
        virtual void setVisible(bool visible);
        [[nodiscard]] virtual bool visible() const;

    protected:
        friend class Container;
        friend class WidgetKit;

        Widget(WidgetKit& kit, ElementComponent* element);

        /// Sizes the widget from its content, once a frame before the layout.
        virtual void sync() {}

        /// A new element entity under `parent`, anchored and pivoted at its parent's bottom left.
        ElementComponent* makeElement(Entity* parent, const std::string& name, ElementType type, float width,
                                      float height, bool useInput = false) const;
        /// A text element: left aligned, one line, sized to its text.
        ElementComponent* makeText(Entity* parent, const std::string& text, bool bold = false) const;
        /// Fixes the widget's width in a column (or a stretched row), where it would otherwise fill it.
        void keepWidth(float width) const;

        WidgetKit& _kit;
        ElementComponent* _element;
        /// Clears `_element` when the entity is destroyed under the widget.
        EventHandlePtr _destroyHandle;
    };

    struct LabelOptions
    {
        /// Reads `[color="#rrggbb"]...[/color]` tags; a bracket then needs escaping (`\[`).
        bool markup = false;
        /// Wraps at the column's width (in a row it never wraps).
        bool wrap = false;
        bool bold = false;
        /// Unset: the theme's text colour.
        std::optional<Color> color;
    };

    class Label : public Widget
    {
    public:
        void setText(const std::string& text);
        [[nodiscard]] const std::string& text() const;
        void setColor(const Color& color);

    private:
        friend class Container;
        Label(WidgetKit& kit, Entity* parent, bool inRow, const std::string& text, const LabelOptions& options);
        void sync() override;

        ElementComponent* _text = nullptr;
    };

    class Button : public Widget
    {
    public:
        void setText(const std::string& text);
        void onClick(std::function<void()> callback) { _onClick = std::move(callback); }
        /// A disabled button shows dimmed and does not click.
        void setEnabled(bool enabled);
        [[nodiscard]] bool isEnabled() const;
        /// Fills its column's width instead of fitting its text.
        void setFillWidth(bool fill);
        /// Clicks it as the user would: fires the callback when enabled.
        void click();

    private:
        friend class Container;
        Button(WidgetKit& kit, Entity* parent, const std::string& text, std::function<void()> onClick);
        void sync() override;

        ElementComponent* _label = nullptr;
        ButtonComponent* _button = nullptr;
        std::function<void()> _onClick;
        bool _fill = false;
        float _keptWidth = -1.0f;
        EventHandlePtr _clickHandle;
    };

    class Checkbox : public Widget
    {
    public:
        [[nodiscard]] bool checked() const { return _checked; }
        void setChecked(bool checked);
        void setText(const std::string& text);
        void onChange(std::function<void(bool)> callback) { _onChange = std::move(callback); }
        /// Toggles it as the user would: fires the callback.
        void toggle();

    private:
        friend class Container;
        Checkbox(WidgetKit& kit, Entity* parent, const std::string& text, bool checked,
                 std::function<void(bool)> onChange);
        void sync() override;
        void show();

        ElementComponent* _box = nullptr;
        ElementComponent* _mark = nullptr;
        ElementComponent* _label = nullptr;
        bool _checked = false;
        std::function<void(bool)> _onChange;
        EventHandlePtr _clickHandle;
    };

    class RadioGroup : public Widget
    {
    public:
        /// -1 when none is selected.
        [[nodiscard]] int selected() const { return _selected; }
        /// Out of range selects none.
        void setSelected(int index);
        [[nodiscard]] int count() const { return static_cast<int>(_options.size()); }
        void onChange(std::function<void(int)> callback) { _onChange = std::move(callback); }
        /// Selects it as the user would: fires the callback when the selection changes.
        void select(int index);

    private:
        friend class Container;
        struct Option
        {
            ElementComponent* row = nullptr;
            ElementComponent* ring = nullptr;
            ElementComponent* dot = nullptr;
            ElementComponent* label = nullptr;
            EventHandlePtr clickHandle;
        };

        RadioGroup(WidgetKit& kit, Entity* parent, const std::vector<std::string>& options, int selected,
                   std::function<void(int)> onChange, Orientation orientation);
        void sync() override;
        void show();

        std::vector<Option> _options;
        int _selected = -1;
        std::function<void(int)> _onChange;
        LayoutGroupComponent* _layout = nullptr;
    };

    /// A track with a handle: a press anywhere on the track takes the value there, and the
    /// handle follows the pointer while it is held.
    struct SliderOptions
    {
        /// Values snap to multiples of the step from the minimum; 0 is continuous.
        float step = 0.0f;
        /// printf format of the value shown on the track.
        std::string format = "%.2f";
    };

    class Slider : public Widget
    {
    public:
        [[nodiscard]] float value() const { return _value; }
        /// Clamped to the range and snapped to the step.
        void setValue(float value);
        void setRange(float min, float max);
        [[nodiscard]] float min() const { return _min; }
        [[nodiscard]] float max() const { return _max; }
        void onChange(std::function<void(float)> callback) { _onChange = std::move(callback); }

        /// The value at a track fraction (0 left, 1 right), clamped and snapped.
        [[nodiscard]] float valueAt(float fraction) const;
        /// The track fraction of a value.
        [[nodiscard]] float fractionOf(float value) const;

    private:
        friend class Container;
        Slider(WidgetKit& kit, Entity* parent, bool inRow, const std::string& text, float min, float max, float value,
               std::function<void(float)> onChange, SliderOptions options);
        void sync() override;
        void show();

        ElementComponent* _track = nullptr;
        ElementComponent* _handle = nullptr;
        ElementComponent* _valueText = nullptr;
        ElementComponent* _label = nullptr;
        float _min;
        float _max;
        float _value;
        SliderOptions _options;
        std::function<void(float)> _onChange;
        bool _inRow;
        bool _dragging = false;
        std::vector<EventHandlePtr> _handles;
    };

    class ProgressBar : public Widget
    {
    public:
        /// 0 to 1.
        void setFraction(float fraction);
        [[nodiscard]] float fraction() const { return _fraction; }
        /// Shown centred on the bar; empty shows the percentage.
        void setOverlay(const std::string& text);
        void setColor(const Color& fill);

    private:
        friend class Container;
        ProgressBar(WidgetKit& kit, Entity* parent, bool inRow, float fraction, const std::string& overlay);
        void show();

        ElementComponent* _fill = nullptr;
        ElementComponent* _text = nullptr;
        float _fraction = 0.0f;
        std::string _overlay;
    };

    class StatusDot : public Widget
    {
    public:
        void setColor(const Color& color);
        void setText(const std::string& text);

    private:
        friend class Container;
        StatusDot(WidgetKit& kit, Entity* parent, const Color& color, const std::string& text);
        void sync() override;

        ElementComponent* _dot = nullptr;
        ElementComponent* _label = nullptr;
    };

    class Image : public Widget
    {
    public:
        /// Borrowed: whoever owns it must outlive the widget. Null shows nothing.
        void setTexture(Texture* texture);
        void setSize(float width, float height);

    private:
        friend class Container;
        Image(WidgetKit& kit, Entity* parent, Texture* texture, float width, float height);
    };

    class Table;
    class Chart;
    struct ChartOptions;

    /// A column (or a row) of widgets. Every widget it makes is owned by it.
    class Container : public Widget
    {
    public:
        ~Container() override;

        Label* label(const std::string& text, const LabelOptions& options = {});
        Button* button(const std::string& text, std::function<void()> onClick = {});
        Checkbox* checkbox(const std::string& text, bool checked = false, std::function<void(bool)> onChange = {});
        RadioGroup* radioGroup(const std::vector<std::string>& options, int selected = 0,
                               std::function<void(int)> onChange = {},
                               Orientation orientation = Orientation::Vertical);
        /// The text is the slider's label, right of its track; empty for none.
        Slider* slider(const std::string& text, float min, float max, float value,
                       std::function<void(float)> onChange = {}, const SliderOptions& options = {});
        ProgressBar* progressBar(float fraction = 0.0f, const std::string& overlay = {});
        StatusDot* statusDot(const Color& color, const std::string& text = {});
        Image* image(Texture* texture, float width, float height);
        Widget* separator();
        /// Unset: the theme's spacing.
        Widget* spacing(float size = -1.0f);
        /// Widgets side by side.
        Container* row();
        Table* table(int columns);
        /// Columns as wide as their shares of the row: {1, 2} gives the second twice the first.
        Table* table(const std::vector<float>& shares);
        /// A chart (framework/ui/chart.h): the column's width, or the theme's panel width in a row.
        Chart* chart();
        Chart* chart(const ChartOptions& options);

        /// Destroys every widget in it.
        void clear();

        [[nodiscard]] bool horizontal() const { return _horizontal; }

        /// A column or row element under `parent` with its layout group; `equalCells` makes a
        /// row stretch its children by their layout children's shares and start them at its top.
        static ElementComponent* makeContainerElement(WidgetKit& kit, Entity* parent, bool horizontal,
                                                      bool equalCells = false);

    protected:
        friend class Table;
        friend class WidgetKit;

        Container(WidgetKit& kit, ElementComponent* element, bool horizontal);
        void sync() override;
        /// After the layout gave the container its height.
        virtual void contentResized() {}

        template <typename T>
        T* adopt(T* widget)
        {
            _children.push_back(std::unique_ptr<Widget>(widget));
            return widget;
        }

        Entity* contentEntity() const;

        std::vector<std::unique_ptr<Widget>> _children;
        bool _horizontal;
        EventHandlePtr _reflowHandle;
    };

    /// Rows of cells, equal or by the shares given; each cell is a column.
    class Table : public Widget
    {
    public:
        ~Table() override;

        /// A new row; its cells are `cell(row, 0..columns-1)`.
        int addRow();
        [[nodiscard]] Container* cell(int row, int column) const;
        [[nodiscard]] int rows() const;
        [[nodiscard]] int columns() const { return _columns; }

    private:
        friend class Container;
        Table(WidgetKit& kit, Entity* parent, std::vector<float> shares);
        void sync() override;

        std::unique_ptr<Container> _body;
        int _columns;
        std::vector<float> _shares;
    };

    enum class PanelCorner
    {
        TopLeft,
        TopRight,
        BottomLeft,
        BottomRight
    };

    struct PanelOptions
    {
        std::string title;
        /// The corner of the screen the panel keeps its offset from.
        PanelCorner corner = PanelCorner::TopLeft;
        /// From that corner, inward, in screen units.
        Vector2 offset = Vector2(16.0f, 16.0f);
        /// 0: the theme's panel width.
        float width = 0.0f;
        /// No title bar: no collapse, no drag.
        bool titleBar = true;
        bool collapsible = true;
        bool draggable = true;
        /// Unset: the theme's panel opacity.
        std::optional<float> opacity;
    };

    /// A framed column on a screen, with a title bar that collapses it and drags it. Its height
    /// follows its widgets.
    class Panel : public Container
    {
    public:
        ~Panel() override;

        void setTitle(const std::string& title);
        void setCollapsed(bool collapsed);
        [[nodiscard]] bool collapsed() const { return _collapsed; }
        void setOffset(const Vector2& offset);
        [[nodiscard]] const Vector2& offset() const { return _offset; }
        void setWidth(float width);
        void setOpacity(float opacity);
        /// Hides the whole panel.
        void setVisible(bool visible) override;
        [[nodiscard]] bool visible() const override;

        /// The frame (the panel's root element); the widgets are in element().
        [[nodiscard]] ElementComponent* frame() const { return _frame; }

    private:
        friend class WidgetKit;
        Panel(WidgetKit& kit, Entity* screen, const PanelOptions& options);
        void sync() override;
        void contentResized() override;
        void place();
        void resize();

        ElementComponent* _frame = nullptr;
        ElementComponent* _titleBar = nullptr;
        ElementComponent* _titleSquare = nullptr;
        ElementComponent* _title = nullptr;
        ElementComponent* _arrow = nullptr;
        PanelOptions _options;
        Vector2 _offset;
        float _width;
        bool _collapsed = false;
        bool _dragging = false;
        bool _dragMoved = false;
        Vector2 _dragStartPointer;
        Vector2 _dragStartOffset;
        EventHandlePtr _frameDestroyHandle;
        std::vector<EventHandlePtr> _handles;
    };

    /// The kit: a theme, the generated shapes, and the panels made with it.
    class WidgetKit
    {
    public:
        WidgetKit(Engine* engine, Theme theme);
        ~WidgetKit();

        WidgetKit(const WidgetKit&) = delete;
        WidgetKit& operator=(const WidgetKit&) = delete;

        /// Registers the systems the kit needs and an ElementInput when there is none. Without
        /// `screenAndElement` it leaves out the screen and element systems, for an application
        /// that registers those itself.
        static void registerSystems(AppOptions& options, bool screenAndElement = true);

        /// A screen-space screen under the root whose units are window points.
        ScreenComponent* createScreen(int priority = 0) const;

        /// A panel on `screen` (a screen entity); the kit owns it.
        Panel* createPanel(Entity* screen, const PanelOptions& options = {});
        void destroyPanel(Panel* panel);

        [[nodiscard]] const Theme& theme() const { return _theme; }
        [[nodiscard]] Engine* engine() const { return _engine; }
        [[nodiscard]] const std::shared_ptr<Sprite>& sprite(const WidgetShape shape) const
        {
            return _atlas->sprite(shape);
        }
        /// The shapes' texture, for geometry that addresses it directly (a chart's strokes).
        [[nodiscard]] Texture* shapeTexture() const { return _atlas->texture(); }

        /// Sizes every panel's widgets; the kit calls it once a frame, before the layout.
        void sync();

    private:
        Engine* _engine;
        Theme _theme;
        std::unique_ptr<WidgetAtlas> _atlas;
        std::vector<std::unique_ptr<Panel>> _panels;
    };
}

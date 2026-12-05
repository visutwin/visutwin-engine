// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.12.2026
//
#include "widgets.h"

#include "chart.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/math/vector3.h"
#include "core/math/vector4.h"
#include "framework/appOptions.h"
#include "framework/components/button/buttonComponent.h"
#include "framework/components/button/buttonComponentSystem.h"
#include "framework/components/element/elementComponentSystem.h"
#include "framework/components/layoutchild/layoutChildComponent.h"
#include "framework/components/layoutchild/layoutChildComponentSystem.h"
#include "framework/components/layoutgroup/layoutGroupComponent.h"
#include "framework/components/layoutgroup/layoutGroupComponentSystem.h"
#include "framework/components/screen/screenComponent.h"
#include "framework/components/screen/screenComponentSystem.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "framework/input/elementInput.h"

namespace visutwin::canvas::ui
{
    namespace
    {
        const Vector4 kLeftMiddle(0.0f, 0.5f, 0.0f, 0.5f);
        const Vector4 kRightMiddle(1.0f, 0.5f, 1.0f, 0.5f);
        const Vector4 kCentre(0.5f, 0.5f, 0.5f, 0.5f);
        const Vector4 kTopLeft(0.0f, 1.0f, 0.0f, 1.0f);

        Color dimmed(const Color& c, const float amount)
        {
            return Color(c.r * amount, c.g * amount, c.b * amount, c.a);
        }

        void placeElement(ElementComponent* element, const Vector4& anchor, const Vector2& pivot, const float x,
                   const float y)
        {
            element->setAnchor(anchor);
            element->setPivot(pivot);
            element->entity()->setLocalPosition(x, y, 0.0f);
        }

        /// Sets the element's width only when it differs, so an unchanged frame reflows nothing.
        void setWidthIfChanged(ElementComponent* element, const float width)
        {
            if (element && std::abs(element->width() - width) > 0.01f) {
                element->setWidth(width);
            }
        }

        void setHeightIfChanged(ElementComponent* element, const float height)
        {
            if (element && std::abs(element->height() - height) > 0.01f) {
                element->setHeight(height);
            }
        }

        /// The text's drawn width; 0 without a font.
        float textWidth(const ElementComponent* text)
        {
            return text && text->fontResource() ? text->textWidth() : 0.0f;
        }

        void stopPropagation(ElementInputEvent* event)
        {
            if (event) {
                event->stopPropagation();
            }
        }

        /// The left and right edges of an element in canvas points.
        std::pair<float, float> canvasSpan(ElementComponent* element)
        {
            const auto& corners = element->canvasCorners();
            return {std::min(corners[0].x, corners[2].x), std::max(corners[0].x, corners[2].x)};
        }
    }

    // ---- Widget -----------------------------------------------------------------------------

    Widget::Widget(WidgetKit& kit, ElementComponent* element)
        : _kit(kit), _element(element)
    {
        if (_element) {
            _destroyHandle = _element->entity()->on("destroy", [this]() { _element = nullptr; });
        }
    }

    Widget::~Widget()
    {
        if (!_element) {
            return;
        }
        Entity* entity = _element->entity();
        _destroyHandle->off();
        _element = nullptr;
        if (GraphNode* parent = entity->parent()) {
            // The returned ownership frees the subtree here.
            const std::unique_ptr<GraphNode> owned = parent->removeChild(entity);
        } else {
            entity->destroy();
        }
    }

    Entity* Widget::entity() const
    {
        return _element ? _element->entity() : nullptr;
    }

    void Widget::setVisible(const bool visible)
    {
        if (Entity* e = entity()) {
            e->setEnabled(visible);
        }
    }

    bool Widget::visible() const
    {
        const Entity* e = entity();
        return e && e->enabledLocal();
    }

    ElementComponent* Widget::makeElement(Entity* parent, const std::string& name, const ElementType type,
                                          const float width, const float height, const bool useInput) const
    {
        auto* entity = new Entity();
        entity->setEngine(_kit.engine());
        entity->setName(name);
        auto* element = static_cast<ElementComponent*>(entity->addComponent<ElementComponent>());
        element->setup(ElementDesc{.type = type, .anchor = Vector4(0.0f, 0.0f, 0.0f, 0.0f),
                                   .pivot = Vector2(0.0f, 0.0f), .width = width, .height = height,
                                   .useInput = useInput});
        parent->addChild(entity);
        return element;
    }

    ElementComponent* Widget::makeText(Entity* parent, const std::string& text, const bool bold) const
    {
        const Theme& theme = _kit.theme();
        ElementComponent* element = makeElement(parent, "text", ElementType::Text, 0.0f,
                                                static_cast<float>(theme.fontSize));
        // Every text setting before the font, so the text is laid out once, with them all.
        element->setAutoWidth(true);
        element->setAutoHeight(true);
        element->setWrapLines(false);
        element->setHorizontalAlign(ElementHorizontalAlign::Left);
        element->setVerticalAlign(0.5f);
        element->setColor(theme.text);
        element->setFontSize(bold ? theme.titleFontSize : theme.fontSize);
        element->setFontResource(bold ? theme.bold() : theme.font);
        element->setText(text);
        return element;
    }

    void Widget::keepWidth(const float width) const
    {
        Entity* e = entity();
        if (!e) {
            return;
        }
        auto* child = e->findComponent<LayoutChildComponent>();
        if (!child) {
            child = static_cast<LayoutChildComponent*>(e->addComponent<LayoutChildComponent>());
        }
        if (width < 0.0f) {
            child->setMaxWidth(std::nullopt);
        } else {
            child->setMaxWidth(width);
        }
    }

    // ---- Label ------------------------------------------------------------------------------

    Label::Label(WidgetKit& kit, Entity* parent, const bool inRow, const std::string& text,
                 const LabelOptions& options)
        : Widget(kit, nullptr)
    {
        const Theme& theme = kit.theme();
        _text = makeElement(parent, "label", ElementType::Text, 0.0f, static_cast<float>(theme.fontSize));
        _text->setAutoWidth(inRow);
        _text->setAutoHeight(true);
        _text->setWrapLines(options.wrap && !inRow);
        _text->setEnableMarkup(options.markup);
        _text->setHorizontalAlign(ElementHorizontalAlign::Left);
        _text->setVerticalAlign(0.5f);
        _text->setColor(options.color.value_or(theme.text));
        _text->setFontSize(theme.fontSize);
        _text->setFontResource(options.bold ? theme.bold() : theme.font);
        _text->setText(text);
        _element = _text;
        _destroyHandle = _text->entity()->on("destroy", [this]() { _element = nullptr; });
    }

    void Label::setText(const std::string& text)
    {
        if (_element && _text->text() != text) {
            _text->setText(text);
        }
    }

    const std::string& Label::text() const
    {
        static const std::string empty;
        return _element ? _text->text() : empty;
    }

    void Label::setColor(const Color& color)
    {
        if (_element) {
            _text->setColor(color);
        }
    }

    void Label::sync()
    {
        // A wrapped label breaks at the width the column gave it, which it learns only after the
        // layout: lay the text out again when that width changed.
        if (_element && _text->wrapLines() && std::abs(_text->width() - _text->calculatedWidth()) > 0.5f) {
            _text->setWidth(_text->calculatedWidth());
        }
    }

    // ---- Button -----------------------------------------------------------------------------

    Button::Button(WidgetKit& kit, Entity* parent, const std::string& text, std::function<void()> onClick)
        : Widget(kit, nullptr), _onClick(std::move(onClick))
    {
        const Theme& theme = kit.theme();
        ElementComponent* frame = makeElement(parent, "button", ElementType::Image, 0.0f, theme.rowHeight, true);
        frame->setSprite(kit.sprite(WidgetShape::Rounded));
        frame->setColor(theme.field);
        _element = frame;
        _destroyHandle = frame->entity()->on("destroy", [this]() { _element = nullptr; });

        _label = makeText(frame->entity(), text);
        placeElement(_label, kCentre, Vector2(0.5f, 0.5f), 0.0f, 0.0f);

        _button = static_cast<ButtonComponent*>(frame->entity()->addComponent<ButtonComponent>());
        _button->setImageEntity(frame->entity());
        _button->setHoverTint(theme.fieldHover);
        _button->setPressedTint(theme.fieldActive);
        _button->setInactiveTint(dimmed(theme.field, 0.7f));
        _clickHandle = _button->on("click", [this]() {
            if (_onClick) {
                _onClick();
            }
        });
        sync();
    }

    void Button::setText(const std::string& text)
    {
        if (_element && _label->text() != text) {
            _label->setText(text);
            sync();
        }
    }

    void Button::setEnabled(const bool enabled)
    {
        if (_element) {
            _button->setActive(enabled);
            _label->setColor(enabled ? _kit.theme().text : _kit.theme().mutedText);
        }
    }

    bool Button::isEnabled() const
    {
        return _element && _button->isActive();
    }

    void Button::setFillWidth(const bool fill)
    {
        _fill = fill;
        _keptWidth = -1.0f;
        sync();
    }

    void Button::click()
    {
        if (isEnabled() && _onClick) {
            _onClick();
        }
    }

    void Button::sync()
    {
        if (!_element) {
            return;
        }
        const float width = _fill ? 0.0f : textWidth(_label) + 2.0f * _kit.theme().padding;
        setWidthIfChanged(_element, width);
        const float kept = _fill ? -1.0f : width;
        if (kept != _keptWidth) {
            _keptWidth = kept;
            keepWidth(kept);
        }
    }

    // ---- Checkbox ---------------------------------------------------------------------------

    Checkbox::Checkbox(WidgetKit& kit, Entity* parent, const std::string& text, const bool checked,
                       std::function<void(bool)> onChange)
        : Widget(kit, nullptr), _checked(checked), _onChange(std::move(onChange))
    {
        const Theme& theme = kit.theme();
        ElementComponent* row = makeElement(parent, "checkbox", ElementType::Group, 0.0f, theme.rowHeight, true);
        _element = row;
        _destroyHandle = row->entity()->on("destroy", [this]() { _element = nullptr; });

        const float box = theme.rowHeight - 4.0f;
        _box = makeElement(row->entity(), "box", ElementType::Image, box, box);
        _box->setSprite(kit.sprite(WidgetShape::Rounded));
        _box->setColor(theme.field);
        placeElement(_box, kLeftMiddle, Vector2(0.0f, 0.5f), 0.0f, 0.0f);

        _mark = makeElement(_box->entity(), "check", ElementType::Image, box - 2.0f, box - 2.0f);
        _mark->setSprite(kit.sprite(WidgetShape::Check));
        _mark->setColor(theme.accent);
        placeElement(_mark, kCentre, Vector2(0.5f, 0.5f), 0.0f, 0.0f);

        _label = makeText(row->entity(), text);
        placeElement(_label, kLeftMiddle, Vector2(0.0f, 0.5f), box + theme.spacing, 0.0f);

        auto* button = static_cast<ButtonComponent*>(row->entity()->addComponent<ButtonComponent>());
        button->setImageEntity(_box->entity());
        button->setHoverTint(theme.fieldHover);
        button->setPressedTint(theme.fieldActive);
        _clickHandle = button->on("click", [this]() { toggle(); });
        show();
        sync();
    }

    void Checkbox::setChecked(const bool checked)
    {
        _checked = checked;
        show();
    }

    void Checkbox::setText(const std::string& text)
    {
        if (_element) {
            _label->setText(text);
        }
    }

    void Checkbox::toggle()
    {
        setChecked(!_checked);
        if (_onChange) {
            _onChange(_checked);
        }
    }

    void Checkbox::show()
    {
        if (_element) {
            _mark->entity()->setEnabled(_checked);
        }
    }

    void Checkbox::sync()
    {
        if (_element) {
            setWidthIfChanged(_element, _box->width() + _kit.theme().spacing + textWidth(_label));
        }
    }

    // ---- RadioGroup -------------------------------------------------------------------------

    RadioGroup::RadioGroup(WidgetKit& kit, Entity* parent, const std::vector<std::string>& options,
                           const int selected, std::function<void(int)> onChange, const Orientation orientation)
        : Widget(kit, nullptr), _onChange(std::move(onChange))
    {
        const Theme& theme = kit.theme();
        ElementComponent* group = makeElement(parent, "radio-group", ElementType::Group, 0.0f, theme.rowHeight);
        _element = group;
        _destroyHandle = group->entity()->on("destroy", [this]() { _element = nullptr; });

        const bool vertical = orientation == Orientation::Vertical;
        _layout = static_cast<LayoutGroupComponent*>(group->entity()->addComponent<LayoutGroupComponent>());
        _layout->setOrientation(orientation);
        _layout->setAlignment(Vector2(0.0f, 1.0f));
        _layout->setSpacing(vertical ? Vector2(0.0f, theme.spacing) : Vector2(theme.spacing * 2.0f, 0.0f));
        _layout->setWidthFitting(vertical ? LayoutFitting::Stretch : LayoutFitting::None);
        _layout->on("reflow", [this, vertical](const Vector4& bounds) {
            if (!_element) {
                return;
            }
            setHeightIfChanged(_element, bounds.getW());
            if (!vertical) {
                setWidthIfChanged(_element, bounds.getZ());
            }
        });

        const float ring = theme.rowHeight - 4.0f;
        for (size_t i = 0; i < options.size(); ++i) {
            Option option;
            option.row = makeElement(group->entity(), "option", ElementType::Group, 0.0f, theme.rowHeight, true);
            option.ring = makeElement(option.row->entity(), "ring", ElementType::Image, ring, ring);
            option.ring->setSprite(kit.sprite(WidgetShape::Circle));
            option.ring->setColor(theme.field);
            placeElement(option.ring, kLeftMiddle, Vector2(0.0f, 0.5f), 0.0f, 0.0f);
            option.dot = makeElement(option.ring->entity(), "dot", ElementType::Image, ring * 0.5f, ring * 0.5f);
            option.dot->setSprite(kit.sprite(WidgetShape::Circle));
            option.dot->setColor(theme.accent);
            placeElement(option.dot, kCentre, Vector2(0.5f, 0.5f), 0.0f, 0.0f);
            option.label = makeText(option.row->entity(), options[i]);
            placeElement(option.label, kLeftMiddle, Vector2(0.0f, 0.5f), ring + theme.spacing, 0.0f);

            auto* button = static_cast<ButtonComponent*>(option.row->entity()->addComponent<ButtonComponent>());
            button->setImageEntity(option.ring->entity());
            button->setHoverTint(theme.fieldHover);
            button->setPressedTint(theme.fieldActive);
            option.clickHandle = button->on("click", [this, i]() { select(static_cast<int>(i)); });
            _options.push_back(std::move(option));
        }
        setSelected(selected);
        sync();
    }

    void RadioGroup::setSelected(const int index)
    {
        _selected = index >= 0 && index < count() ? index : -1;
        show();
    }

    void RadioGroup::select(const int index)
    {
        const int previous = _selected;
        setSelected(index);
        if (_selected != previous && _onChange) {
            _onChange(_selected);
        }
    }

    void RadioGroup::show()
    {
        if (!_element) {
            return;
        }
        for (int i = 0; i < count(); ++i) {
            _options[static_cast<size_t>(i)].dot->entity()->setEnabled(i == _selected);
        }
    }

    void RadioGroup::sync()
    {
        if (!_element) {
            return;
        }
        for (const Option& option : _options) {
            setWidthIfChanged(option.row, option.ring->width() + _kit.theme().spacing + textWidth(option.label));
        }
    }

    // ---- Slider -----------------------------------------------------------------------------

    Slider::Slider(WidgetKit& kit, Entity* parent, const bool inRow, const std::string& text, const float min,
                   const float max, const float value, std::function<void(float)> onChange, SliderOptions options)
        : Widget(kit, nullptr), _min(min), _max(max), _value(value), _options(std::move(options)),
          _onChange(std::move(onChange)), _inRow(inRow)
    {
        const Theme& theme = kit.theme();
        ElementComponent* row = makeElement(parent, "slider", ElementType::Group, 0.0f, theme.rowHeight);
        _element = row;
        _destroyHandle = row->entity()->on("destroy", [this]() { _element = nullptr; });

        _track = makeElement(row->entity(), "track", ElementType::Image, 0.0f, theme.rowHeight, true);
        _track->setSprite(kit.sprite(WidgetShape::Rounded));
        _track->setColor(theme.field);
        placeElement(_track, kLeftMiddle, Vector2(0.0f, 0.5f), 0.0f, 0.0f);

        const float handleWidth = std::round(theme.rowHeight * 0.6f);
        _handle = makeElement(_track->entity(), "handle", ElementType::Image, handleWidth, theme.rowHeight - 4.0f);
        _handle->setSprite(kit.sprite(WidgetShape::Rounded));
        _handle->setColor(theme.accent);
        placeElement(_handle, kLeftMiddle, Vector2(0.0f, 0.5f), 2.0f, 0.0f);

        _valueText = makeText(_track->entity(), "");
        placeElement(_valueText, kCentre, Vector2(0.5f, 0.5f), 0.0f, 0.0f);

        if (!text.empty()) {
            _label = makeText(row->entity(), text);
            placeElement(_label, kRightMiddle, Vector2(1.0f, 0.5f), 0.0f, 0.0f);
        }

        // The press and every move while held take the value under the pointer.
        const auto drag = [this](ElementInputEvent* event) {
            if (!event || !_element) {
                return;
            }
            const auto [left, right] = canvasSpan(_track);
            const float travel = right - left - _handle->width() - 4.0f;
            const float fraction = travel > 0.0f ? (event->x - left - 2.0f - _handle->width() * 0.5f) / travel : 0.0f;
            const float previous = _value;
            setValue(valueAt(fraction));
            if (_value != previous && _onChange) {
                _onChange(_value);
            }
        };
        _handles.push_back(_track->on("mousedown", [this, drag](ElementInputEvent* event) {
            _dragging = true;
            drag(event);
        }));
        _handles.push_back(_track->on("mousemove", [this, drag](ElementInputEvent* event) {
            if (_dragging) {
                drag(event);
            }
        }));
        _handles.push_back(_track->on("mouseup", [this]() { _dragging = false; }));
        _handles.push_back(_track->on("touchstart", [drag](ElementInputEvent* event) { drag(event); }));
        _handles.push_back(_track->on("touchmove", [drag](ElementInputEvent* event) { drag(event); }));

        _value = valueAt(fractionOf(value));
        sync();
    }

    float Slider::valueAt(const float fraction) const
    {
        float value = _min + std::clamp(fraction, 0.0f, 1.0f) * (_max - _min);
        if (_options.step > 0.0f) {
            value = _min + std::round((value - _min) / _options.step) * _options.step;
        }
        return std::clamp(value, std::min(_min, _max), std::max(_min, _max));
    }

    float Slider::fractionOf(const float value) const
    {
        return _max != _min ? std::clamp((value - _min) / (_max - _min), 0.0f, 1.0f) : 0.0f;
    }

    void Slider::setValue(const float value)
    {
        _value = valueAt(fractionOf(value));
        show();
    }

    void Slider::setRange(const float min, const float max)
    {
        _min = min;
        _max = max;
        setValue(_value);
    }

    void Slider::show()
    {
        if (!_element) {
            return;
        }
        const float travel = std::max(_track->calculatedWidth() - _handle->width() - 4.0f, 0.0f);
        const float handleX = 2.0f + fractionOf(_value) * travel;
        if (const Vector3 pos = _handle->entity()->localPosition();
            pos.getX() != handleX || pos.getY() != 0.0f || pos.getZ() != 0.0f) {
            _handle->entity()->setLocalPosition(handleX, 0.0f, 0.0f);
        }
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), _options.format.c_str(), static_cast<double>(_value));
        if (_valueText->text() != buffer) {
            _valueText->setText(buffer);
        }
    }

    void Slider::sync()
    {
        if (!_element) {
            return;
        }
        const Theme& theme = _kit.theme();
        const float labelWidth = _label ? textWidth(_label) + theme.spacing : 0.0f;
        if (_inRow) {
            setWidthIfChanged(_element, theme.rowFieldWidth + labelWidth);
        }
        setWidthIfChanged(_track, std::max(_element->calculatedWidth() - labelWidth, theme.rowHeight));
        show();
    }

    // ---- ProgressBar ------------------------------------------------------------------------

    ProgressBar::ProgressBar(WidgetKit& kit, Entity* parent, const bool inRow, const float fraction,
                             const std::string& overlay)
        : Widget(kit, nullptr), _overlay(overlay)
    {
        const Theme& theme = kit.theme();
        ElementComponent* bar = makeElement(parent, "progress", ElementType::Image,
                                            inRow ? theme.rowFieldWidth : 0.0f, theme.rowHeight);
        bar->setSprite(kit.sprite(WidgetShape::Rounded));
        bar->setColor(theme.field);
        _element = bar;
        _destroyHandle = bar->entity()->on("destroy", [this]() { _element = nullptr; });

        auto* fillEntity = new Entity();
        fillEntity->setEngine(kit.engine());
        fillEntity->setName("fill");
        _fill = static_cast<ElementComponent*>(fillEntity->addComponent<ElementComponent>());
        _fill->setup(ElementDesc{.type = ElementType::Image, .anchor = Vector4(0.0f, 0.0f, 0.0f, 1.0f),
                                 .pivot = Vector2(0.0f, 0.5f), .margin = Vector4(0.0f, 0.0f, 0.0f, 0.0f)});
        _fill->setSprite(kit.sprite(WidgetShape::Rounded));
        _fill->setColor(theme.accent);
        bar->entity()->addChild(fillEntity);

        _text = makeText(bar->entity(), "");
        placeElement(_text, kCentre, Vector2(0.5f, 0.5f), 0.0f, 0.0f);
        setFraction(fraction);
    }

    void ProgressBar::setFraction(const float fraction)
    {
        _fraction = std::clamp(fraction, 0.0f, 1.0f);
        show();
    }

    void ProgressBar::setOverlay(const std::string& text)
    {
        _overlay = text;
        show();
    }

    void ProgressBar::setColor(const Color& fill)
    {
        if (_element) {
            _fill->setColor(fill);
        }
    }

    void ProgressBar::show()
    {
        if (!_element) {
            return;
        }
        // The fill's right anchor follows the fraction.
        _fill->entity()->setEnabled(_fraction > 0.0f);
        _fill->setAnchor(Vector4(0.0f, 0.0f, _fraction, 1.0f));
        _fill->setMargin(Vector4(0.0f, 0.0f, 0.0f, 0.0f));
        std::string text = _overlay;
        if (text.empty()) {
            text = std::to_string(static_cast<int>(std::round(_fraction * 100.0f))) + "%";
        }
        if (_text->text() != text) {
            _text->setText(text);
        }
    }

    // ---- StatusDot --------------------------------------------------------------------------

    StatusDot::StatusDot(WidgetKit& kit, Entity* parent, const Color& color, const std::string& text)
        : Widget(kit, nullptr)
    {
        const Theme& theme = kit.theme();
        ElementComponent* row = makeElement(parent, "status", ElementType::Group, 0.0f, theme.rowHeight);
        _element = row;
        _destroyHandle = row->entity()->on("destroy", [this]() { _element = nullptr; });
        const float size = std::round(static_cast<float>(theme.fontSize) * 0.8f);
        _dot = makeElement(row->entity(), "dot", ElementType::Image, size, size);
        _dot->setSprite(kit.sprite(WidgetShape::Circle));
        _dot->setColor(color);
        placeElement(_dot, kLeftMiddle, Vector2(0.0f, 0.5f), 0.0f, 0.0f);
        _label = makeText(row->entity(), text);
        placeElement(_label, kLeftMiddle, Vector2(0.0f, 0.5f), size + theme.spacing, 0.0f);
        sync();
    }

    void StatusDot::setColor(const Color& color)
    {
        if (_element) {
            _dot->setColor(color);
        }
    }

    void StatusDot::setText(const std::string& text)
    {
        if (_element && _label->text() != text) {
            _label->setText(text);
        }
    }

    void StatusDot::sync()
    {
        if (_element) {
            const float labelWidth = _label->text().empty() ? 0.0f : _kit.theme().spacing + textWidth(_label);
            setWidthIfChanged(_element, _dot->width() + labelWidth);
        }
    }

    // ---- Image ------------------------------------------------------------------------------

    Image::Image(WidgetKit& kit, Entity* parent, Texture* texture, const float width, const float height)
        : Widget(kit, nullptr)
    {
        ElementComponent* image = makeElement(parent, "image", ElementType::Image, width, height);
        _element = image;
        _destroyHandle = image->entity()->on("destroy", [this]() { _element = nullptr; });
        setTexture(texture);
        keepWidth(width);
    }

    void Image::setTexture(Texture* texture)
    {
        if (!_element) {
            return;
        }
        _element->setTexture(texture);
        _element->setOpacity(texture ? 1.0f : 0.0f);
    }

    void Image::setSize(const float width, const float height)
    {
        if (_element) {
            _element->setWidth(width);
            _element->setHeight(height);
            keepWidth(width);
        }
    }

    // ---- Container --------------------------------------------------------------------------

    Container::Container(WidgetKit& kit, ElementComponent* element, const bool horizontal)
        : Widget(kit, element), _horizontal(horizontal)
    {
        if (!element) {
            return;
        }
        // The layout gives the container its height (and a row its width): its parent lays it
        // out by them.
        auto* layout = element->entity()->findComponent<LayoutGroupComponent>();
        if (!layout) {
            return;
        }
        _reflowHandle = layout->on("reflow", [this](const Vector4& bounds) {
            if (!_element) {
                return;
            }
            setHeightIfChanged(_element, bounds.getW());
            if (_horizontal && _element->entity()->findComponent<LayoutChildComponent>() == nullptr) {
                setWidthIfChanged(_element, bounds.getZ());
            }
            contentResized();
        });
    }

    Container::~Container()
    {
        if (_reflowHandle) {
            _reflowHandle->off();
        }
        clear();
    }

    ElementComponent* Container::makeContainerElement(WidgetKit& kit, Entity* parent, const bool horizontal,
                                                      const bool equalCells)
    {
        const Theme& theme = kit.theme();
        auto* entity = new Entity();
        entity->setEngine(kit.engine());
        entity->setName(horizontal ? "row" : "column");
        auto* element = static_cast<ElementComponent*>(entity->addComponent<ElementComponent>());
        element->setup(ElementDesc{.type = ElementType::Group, .anchor = Vector4(0.0f, 0.0f, 0.0f, 0.0f),
                                   .pivot = Vector2(0.0f, 0.0f), .width = 0.0f, .height = 0.0f});
        auto* layout = static_cast<LayoutGroupComponent*>(entity->addComponent<LayoutGroupComponent>());
        layout->setOrientation(horizontal ? Orientation::Horizontal : Orientation::Vertical);
        // A row centres its widgets on its height; a table's cells start at its top, so columns of
        // different lengths line up.
        layout->setAlignment(Vector2(0.0f, horizontal && !equalCells ? 0.5f : 1.0f));
        layout->setSpacing(horizontal ? Vector2(theme.spacing, 0.0f) : Vector2(0.0f, theme.spacing));
        if (!horizontal || equalCells) {
            layout->setWidthFitting(LayoutFitting::Stretch);
        }
        parent->addChild(entity);
        return element;
    }

    Entity* Container::contentEntity() const
    {
        return entity();
    }

    void Container::sync()
    {
        for (const auto& child : _children) {
            child->sync();
        }
    }

    void Container::clear()
    {
        // Last first, so no layout sees a half-emptied container in between.
        while (!_children.empty()) {
            _children.pop_back();
        }
    }

    Chart* Container::chart()
    {
        return chart(ChartOptions{});
    }

    Chart* Container::chart(const ChartOptions& options)
    {
        return contentEntity() ? adopt(new Chart(_kit, contentEntity(), _horizontal, options)) : nullptr;
    }

    Label* Container::label(const std::string& text, const LabelOptions& options)
    {
        return contentEntity() ? adopt(new Label(_kit, contentEntity(), _horizontal, text, options)) : nullptr;
    }

    Button* Container::button(const std::string& text, std::function<void()> onClick)
    {
        return contentEntity() ? adopt(new Button(_kit, contentEntity(), text, std::move(onClick))) : nullptr;
    }

    Checkbox* Container::checkbox(const std::string& text, const bool checked, std::function<void(bool)> onChange)
    {
        return contentEntity() ? adopt(new Checkbox(_kit, contentEntity(), text, checked, std::move(onChange)))
                               : nullptr;
    }

    RadioGroup* Container::radioGroup(const std::vector<std::string>& options, const int selected,
                                      std::function<void(int)> onChange, const Orientation orientation)
    {
        return contentEntity()
            ? adopt(new RadioGroup(_kit, contentEntity(), options, selected, std::move(onChange), orientation))
            : nullptr;
    }

    Slider* Container::slider(const std::string& text, const float min, const float max, const float value,
                              std::function<void(float)> onChange, const SliderOptions& options)
    {
        return contentEntity()
            ? adopt(new Slider(_kit, contentEntity(), _horizontal, text, min, max, value, std::move(onChange), options))
            : nullptr;
    }

    ProgressBar* Container::progressBar(const float fraction, const std::string& overlay)
    {
        return contentEntity() ? adopt(new ProgressBar(_kit, contentEntity(), _horizontal, fraction, overlay))
                               : nullptr;
    }

    StatusDot* Container::statusDot(const Color& color, const std::string& text)
    {
        return contentEntity() ? adopt(new StatusDot(_kit, contentEntity(), color, text)) : nullptr;
    }

    Image* Container::image(Texture* texture, const float width, const float height)
    {
        return contentEntity() ? adopt(new Image(_kit, contentEntity(), texture, width, height)) : nullptr;
    }

    Widget* Container::separator()
    {
        if (!contentEntity()) {
            return nullptr;
        }
        const Theme& theme = _kit.theme();
        auto* widget = adopt(new Widget(_kit, nullptr));
        ElementComponent* line = widget->makeElement(contentEntity(), "separator", ElementType::Image,
                                                     _horizontal ? 1.0f : 0.0f, _horizontal ? theme.rowHeight : 1.0f);
        line->setColor(theme.separator);
        widget->_element = line;
        widget->_destroyHandle = line->entity()->on("destroy", [widget]() { widget->_element = nullptr; });
        return widget;
    }

    Widget* Container::spacing(const float size)
    {
        if (!contentEntity()) {
            return nullptr;
        }
        const float gap = size >= 0.0f ? size : _kit.theme().spacing;
        auto* widget = adopt(new Widget(_kit, nullptr));
        ElementComponent* space = widget->makeElement(contentEntity(), "spacing", ElementType::Group,
                                                      _horizontal ? gap : 0.0f, _horizontal ? 1.0f : gap);
        widget->_element = space;
        widget->_destroyHandle = space->entity()->on("destroy", [widget]() { widget->_element = nullptr; });
        return widget;
    }

    Container* Container::row()
    {
        if (!contentEntity()) {
            return nullptr;
        }
        return adopt(new Container(_kit, makeContainerElement(_kit, contentEntity(), true), true));
    }

    Table* Container::table(const int columns)
    {
        return table(std::vector<float>(static_cast<size_t>(std::max(columns, 1)), 1.0f));
    }

    Table* Container::table(const std::vector<float>& shares)
    {
        if (!contentEntity()) {
            return nullptr;
        }
        std::vector<float> positive;
        for (const float share : shares) {
            positive.push_back(std::max(share, 0.01f));
        }
        if (positive.empty()) {
            positive.push_back(1.0f);
        }
        return adopt(new Table(_kit, contentEntity(), std::move(positive)));
    }

    // ---- Table ------------------------------------------------------------------------------

    Table::Table(WidgetKit& kit, Entity* parent, std::vector<float> shares)
        : Widget(kit, nullptr), _columns(static_cast<int>(shares.size())), _shares(std::move(shares))
    {
        _body = std::unique_ptr<Container>(new Container(kit, Container::makeContainerElement(kit, parent, false),
                                                         false));
        _element = _body->element();
        _destroyHandle = _element->entity()->on("destroy", [this]() { _element = nullptr; });
    }

    Table::~Table()
    {
        if (_element) {
            _destroyHandle->off();
            _element = nullptr;
        }
        _body.reset();
    }

    int Table::rows() const
    {
        return _body ? static_cast<int>(_body->_children.size()) : 0;
    }

    int Table::addRow()
    {
        Entity* bodyEntity = _body->entity();
        if (!bodyEntity) {
            return -1;
        }
        // Cells of width 0 with their shares: the row's stretch splits it between them by those.
        ElementComponent* rowElement = Container::makeContainerElement(_kit, bodyEntity, true, true);
        rowElement->entity()->addComponent<LayoutChildComponent>();
        auto* row = _body->adopt(new Container(_kit, rowElement, true));
        for (int c = 0; c < _columns; ++c) {
            ElementComponent* cellElement = Container::makeContainerElement(_kit, rowElement->entity(), false);
            auto* share = static_cast<LayoutChildComponent*>(cellElement->entity()->addComponent<LayoutChildComponent>());
            share->setFitWidthProportion(_shares[static_cast<size_t>(c)]);
            row->adopt(new Container(_kit, cellElement, false));
        }
        return rows() - 1;
    }

    Container* Table::cell(const int row, const int column) const
    {
        if (row < 0 || row >= rows() || column < 0 || column >= _columns) {
            return nullptr;
        }
        auto* rowContainer = static_cast<Container*>(_body->_children[static_cast<size_t>(row)].get());
        return static_cast<Container*>(rowContainer->_children[static_cast<size_t>(column)].get());
    }

    void Table::sync()
    {
        if (_body) {
            _body->sync();
        }
    }

    // ---- Panel ------------------------------------------------------------------------------

    namespace
    {
        /// The frame on `screen` and its content column; returns the column.
        ElementComponent* makePanel(WidgetKit& kit, Entity* screen, const PanelOptions& options)
        {
            const Theme& theme = kit.theme();
            auto* frameEntity = new Entity();
            frameEntity->setEngine(kit.engine());
            frameEntity->setName(options.title.empty() ? "panel" : options.title);
            auto* frame = static_cast<ElementComponent*>(frameEntity->addComponent<ElementComponent>());
            frame->setup(ElementDesc{.type = ElementType::Image, .anchor = kTopLeft, .pivot = Vector2(0.0f, 1.0f),
                                     .width = options.width > 0.0f ? options.width : theme.panelWidth,
                                     .height = theme.titleHeight, .useInput = true});
            frame->setSprite(kit.sprite(WidgetShape::Rounded));
            frame->setColor(theme.panel);
            frame->setOpacity(options.opacity.value_or(theme.panelOpacity));
            screen->addChild(frameEntity);

            ElementComponent* content = Container::makeContainerElement(kit, frameEntity, false);
            content->setAnchor(kTopLeft);
            content->setPivot(Vector2(0.0f, 1.0f));
            return content;
        }
    }

    Panel::Panel(WidgetKit& kit, Entity* screen, const PanelOptions& options)
        : Container(kit, makePanel(kit, screen, options), false), _options(options), _offset(options.offset),
          _width(options.width > 0.0f ? options.width : kit.theme().panelWidth)
    {
        const Theme& theme = kit.theme();
        _frame = static_cast<Entity*>(_element->entity()->parent())->findComponent<ElementComponent>();
        _frameDestroyHandle = _frame->entity()->on("destroy", [this]() {
            _frame = nullptr;
            _titleBar = nullptr;
        });

        // A press or a wheel turn on the panel is the panel's: the mouse and touch devices do not
        // get it, so a camera behind the panel does not move.
        for (const char* name : {"mousedown", "mousewheel", "touchstart"}) {
            _handles.push_back(_frame->on(name, [](ElementInputEvent* event) { stopPropagation(event); }));
        }

        if (options.titleBar) {
            _titleBar = makeElement(_frame->entity(), "title-bar", ElementType::Image, _width, theme.titleHeight,
                                    options.collapsible || options.draggable);
            _titleBar->setSprite(kit.sprite(WidgetShape::Rounded));
            _titleBar->setColor(theme.titleBar);
            placeElement(_titleBar, kTopLeft, Vector2(0.0f, 1.0f), 0.0f, 0.0f);

            // Square lower corners where the bar meets the body.
            _titleSquare = makeElement(_titleBar->entity(), "title-base", ElementType::Image, _width,
                                       std::min(theme.cornerRadius, theme.titleHeight * 0.5f));
            _titleSquare->setColor(theme.titleBar);

            float textX = theme.padding;
            if (options.collapsible) {
                const float size = std::round(static_cast<float>(theme.titleFontSize) * 0.8f);
                _arrow = makeElement(_titleBar->entity(), "arrow", ElementType::Image, size, size);
                _arrow->setSprite(kit.sprite(WidgetShape::Triangle));
                _arrow->setColor(theme.titleText);
                placeElement(_arrow, kLeftMiddle, Vector2(0.5f, 0.5f), theme.padding + size * 0.5f, 0.0f);
                textX += size + theme.spacing;
            }
            _title = makeText(_titleBar->entity(), options.title, true);
            _title->setColor(theme.titleText);
            placeElement(_title, kLeftMiddle, Vector2(0.0f, 0.5f), textX, 0.0f);

            _handles.push_back(_titleBar->on("mousedown", [this](ElementInputEvent* event) {
                if (!event || !_options.draggable) {
                    return;
                }
                _dragging = true;
                _dragMoved = false;
                _dragStartPointer = Vector2(event->x, event->y);
                _dragStartOffset = _offset;
            }));
            _handles.push_back(_titleBar->on("mousemove", [this](ElementInputEvent* event) {
                if (!event || !_dragging || !_frame) {
                    return;
                }
                const ScreenComponent* screenComponent = _frame->screenComponent();
                const float scale = screenComponent && screenComponent->scale() > 0.0f ? screenComponent->scale() : 1.0f;
                const float dx = (event->x - _dragStartPointer.x) / scale;
                const float dy = (event->y - _dragStartPointer.y) / scale;
                if (std::abs(dx) + std::abs(dy) > 3.0f) {
                    _dragMoved = true;
                }
                if (!_dragMoved) {
                    return;
                }
                const bool left = _options.corner == PanelCorner::TopLeft || _options.corner == PanelCorner::BottomLeft;
                const bool top = _options.corner == PanelCorner::TopLeft || _options.corner == PanelCorner::TopRight;
                setOffset(Vector2(_dragStartOffset.x + (left ? dx : -dx),
                                  _dragStartOffset.y + (top ? dy : -dy)));
            }));
            _handles.push_back(_titleBar->on("mouseup", [this]() { _dragging = false; }));
            _handles.push_back(_titleBar->on("click", [this]() {
                if (_options.collapsible && !_dragMoved) {
                    setCollapsed(!_collapsed);
                }
            }));
        }

        place();
        resize();
    }

    Panel::~Panel()
    {
        for (auto& handle : _handles) {
            handle->off();
        }
        _handles.clear();
        // The widgets go with their entities; the frame then holds only the title bar.
        clear();
        if (_frame) {
            _frameDestroyHandle->off();
            Entity* frameEntity = _frame->entity();
            _frame = nullptr;
            if (GraphNode* parent = frameEntity->parent()) {
                const std::unique_ptr<GraphNode> owned = parent->removeChild(frameEntity);
            }
        }
    }

    void Panel::setTitle(const std::string& title)
    {
        if (_title && _frame) {
            _title->setText(title);
        }
    }

    void Panel::setCollapsed(const bool collapsed)
    {
        if (!_frame || !_element) {
            return;
        }
        _collapsed = collapsed;
        _element->entity()->setEnabled(!collapsed);
        if (_titleSquare) {
            _titleSquare->entity()->setEnabled(!collapsed);
        }
        if (_arrow) {
            // The triangle points down while open and right while collapsed.
            _arrow->entity()->setLocalEulerAngles(0.0f, 0.0f, collapsed ? 90.0f : 0.0f);
        }
        resize();
    }

    void Panel::setOffset(const Vector2& offset)
    {
        _offset = offset;
        place();
    }

    void Panel::setWidth(const float width)
    {
        _width = width;
        resize();
    }

    void Panel::setOpacity(const float opacity)
    {
        if (_frame) {
            _frame->setOpacity(opacity);
        }
    }

    void Panel::setVisible(const bool visible)
    {
        if (_frame) {
            _frame->entity()->setEnabled(visible);
        }
    }

    bool Panel::visible() const
    {
        return _frame && _frame->entity()->enabledLocal();
    }

    void Panel::place()
    {
        if (!_frame) {
            return;
        }
        const bool left = _options.corner == PanelCorner::TopLeft || _options.corner == PanelCorner::BottomLeft;
        const bool top = _options.corner == PanelCorner::TopLeft || _options.corner == PanelCorner::TopRight;
        const float ax = left ? 0.0f : 1.0f;
        const float ay = top ? 1.0f : 0.0f;
        _frame->setAnchor(Vector4(ax, ay, ax, ay));
        _frame->setPivot(Vector2(ax, ay));
        _frame->entity()->setLocalPosition(left ? _offset.x : -_offset.x,
                                           top ? -_offset.y : _offset.y, 0.0f);
    }

    void Panel::resize()
    {
        if (!_frame || !_element) {
            return;
        }
        const Theme& theme = _kit.theme();
        const float title = _titleBar ? theme.titleHeight : 0.0f;
        setWidthIfChanged(_frame, _width);
        setWidthIfChanged(_element, _width - 2.0f * theme.padding);
        if (_titleBar) {
            setWidthIfChanged(_titleBar, _width);
            setWidthIfChanged(_titleSquare, _width);
        }
        const float contentY = -(title + theme.padding);
        if (const Vector3 pos = _element->entity()->localPosition();
            pos.getX() != theme.padding || pos.getY() != contentY || pos.getZ() != 0.0f) {
            _element->entity()->setLocalPosition(theme.padding, contentY, 0.0f);
        }
        const float body = _collapsed ? 0.0f : _element->height() + 2.0f * theme.padding;
        setHeightIfChanged(_frame, title + body);
    }

    void Panel::contentResized()
    {
        resize();
    }

    void Panel::sync()
    {
        Container::sync();
        resize();
    }

    // ---- WidgetKit --------------------------------------------------------------------------

    WidgetKit::WidgetKit(Engine* engine, Theme theme)
        : _engine(engine), _theme(theme)
    {
        _atlas = std::make_unique<WidgetAtlas>(engine->graphicsDevice().get(), _theme.cornerRadius);
        if (engine->systems()) {
            engine->systems()->on("update", [this](float) { sync(); }, this);
        }
    }

    WidgetKit::~WidgetKit()
    {
        if (_engine && _engine->systems()) {
            _engine->systems()->off("update", HandleEventCallback(), this);
        }
        _panels.clear();
        _atlas.reset();
    }

    void WidgetKit::registerSystems(AppOptions& options, const bool screenAndElement)
    {
        if (screenAndElement) {
            options.registerComponentSystem<ScreenComponentSystem>();
            options.registerComponentSystem<ElementComponentSystem>();
        }
        options.registerComponentSystem<ButtonComponentSystem>();
        options.registerComponentSystem<LayoutGroupComponentSystem>();
        options.registerComponentSystem<LayoutChildComponentSystem>();
        if (!options.elementInput) {
            options.elementInput = std::make_shared<ElementInput>();
        }
    }

    ScreenComponent* WidgetKit::createScreen(const int priority) const
    {
        auto* entity = new Entity();
        entity->setEngine(_engine);
        entity->setName("widget-screen");
        auto* screen = static_cast<ScreenComponent*>(entity->addComponent<ScreenComponent>());
        // Screen space first: a world-space screen refuses every scale mode but None.
        screen->setScreenSpace(true);
        screen->setScaleMode(ScreenScaleMode::None);
        screen->setPriority(priority);
        _engine->root()->addChild(entity);
        return screen;
    }

    Panel* WidgetKit::createPanel(Entity* screen, const PanelOptions& options)
    {
        if (!screen) {
            return nullptr;
        }
        _panels.push_back(std::unique_ptr<Panel>(new Panel(*this, screen, options)));
        return _panels.back().get();
    }

    void WidgetKit::destroyPanel(Panel* panel)
    {
        std::erase_if(_panels, [panel](const auto& owned) { return owned.get() == panel; });
    }

    void WidgetKit::sync()
    {
        for (const auto& panel : _panels) {
            panel->sync();
        }
    }
}

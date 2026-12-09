// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.12.2026
//
// The widget kit (framework/ui) on a real engine over a stub device, driven through ElementInput:
// the generated shapes, a radio group's single selection, a slider's range and step, a
// checkbox, a panel's collapse and its claim on presses, a table's equal columns, a chart's
// ticks, strokes and series meshes, and Engine::pointerOverUi. Setters never fire a widget's callback; the user's input does.

#include <cmath>
#include <iostream>
#include <limits>
#include <vector>
#include <memory>
#include <string>

#include <SDL3/SDL_events.h>

#include "framework/appOptions.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/element/elementComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/components/screen/screenComponent.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "framework/input/elementInput.h"
#include "framework/ui/chart.h"
#include "framework/ui/widgets.h"
#include "scene/camera.h"
#include "support/check.h"
#include "support/msdfTestFont.h"
#include "support/stubDevice.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    std::shared_ptr<Engine> engine;
    std::shared_ptr<ElementInput> input;

    void update() { engine->update(1.0f / 60.0f); }

    /// The element's centre in canvas points.
    Vector2 centre(ElementComponent* element)
    {
        const auto& corners = element->canvasCorners();
        return {(corners[0].x + corners[2].x) * 0.5f, (corners[0].y + corners[2].y) * 0.5f};
    }

    void clickAt(const Vector2& point)
    {
        input->onMouseMove(point.x, point.y);
        input->onMouseDown(point.x, point.y, MouseButton::Left);
        input->onMouseUp(point.x, point.y, MouseButton::Left);
    }

    /// The child entity of `parent` at `index` (children in creation order).
    Entity* childAt(Entity* parent, const size_t index)
    {
        size_t i = 0;
        for (const auto& child : parent->children()) {
            if (auto* entity = dynamic_cast<Entity*>(child.get()); entity && i++ == index) {
                return entity;
            }
        }
        return nullptr;
    }
}

int main()
{
    std::cout << std::unitbuf;

    std::cout << "shapes\n";
    {
        const ui::WidgetImage image = ui::rasterizeWidgetShapes();
        check(image.width == ui::kWidgetCell * 5 && image.height == ui::kWidgetCell, "five cells in a row");
        const auto alphaIn = [&](const ui::WidgetShape shape, const uint32_t x, const uint32_t y) {
            return image.alpha(static_cast<uint32_t>(shape) * ui::kWidgetCell + x, y);
        };
        check(alphaIn(ui::WidgetShape::Rounded, 32, 32) == 255, "rounded: solid inside");
        check(alphaIn(ui::WidgetShape::Rounded, 0, 32) == 255, "rounded: its edges reach the cell (slices join)");
        check(alphaIn(ui::WidgetShape::Rounded, 0, 0) == 0, "rounded: its corners are cut");
        check(alphaIn(ui::WidgetShape::Circle, 32, 32) == 255 && alphaIn(ui::WidgetShape::Circle, 2, 2) == 0,
              "circle: solid centre, empty corner");
        check(alphaIn(ui::WidgetShape::Check, 27, 44) == 255 && alphaIn(ui::WidgetShape::Check, 50, 50) == 0,
              "check: the stroke's knee is drawn, its open side is not");
        check(alphaIn(ui::WidgetShape::Triangle, 32, 26) == 255 && alphaIn(ui::WidgetShape::Triangle, 32, 52) == 0,
              "triangle: wide at the top, pointing down");
        check(alphaIn(ui::WidgetShape::Circle, 32, 1) > 0 || alphaIn(ui::WidgetShape::Circle, 32, 2) > 0,
              "circle: its edge is antialiased into the cell");
        check(alphaIn(ui::WidgetShape::Line, 10, 32) == 255 && alphaIn(ui::WidgetShape::Line, 10, 20) == 255,
              "line: solid across its middle half");
        check(alphaIn(ui::WidgetShape::Line, 10, 0) < 16 && alphaIn(ui::WidgetShape::Line, 10, 63) < 16,
              "line: nothing at its edges");
        const uint8_t fade = alphaIn(ui::WidgetShape::Line, 10, 8);
        check(fade > 64 && fade < 192, "line: a ramp between");
    }

    std::cout << "chart ticks\n";
    {
        check(ui::niceTicks(0.0, 10.0, 5) == std::vector<double>{0, 2, 4, 6, 8, 10}, "0..10 in fives: steps of 2");
        check(ui::niceTicks(-0.3, 1.05, 3) == std::vector<double>{0.0, 0.5, 1.0}, "a step of 0.5, ends inside");
        check(ui::niceTicks(1.0, 1.0, 4).empty(), "an empty range has none");
        check(near(static_cast<float>(ui::niceStep(700.0, 5)), 100.0f, 1e-3f), "700 over 5 is 140 a step: 100");
        check(ui::formatTick(0.5, 0.5) == "0.5" && ui::formatTick(1500.0, 500.0) == "1500",
              "as many decimals as the step");
        check(ui::formatTick(-0.0, 1.0) == "0", "no negative zero");
    }

    std::cout << "chart strokes\n";
    {
        const ui::ChartUv uv{.u = 0.9f};
        ImageGeometry stroke;
        const std::vector<Vector2> points = {Vector2(0, 0), Vector2(10, 0), Vector2(10, 10)};
        ui::appendStroke(stroke, points, 2.0f, uv);
        check(stroke.vertices.size() == 8 && stroke.indices.size() == 12, "a quad a segment");
        check(near(std::abs(stroke.vertices[0].y - stroke.vertices[1].y), 4.0f, 1e-4f),
              "the quad is twice the width across (its outer halves fade)");
        check(near(stroke.vertices[0].x, -1.0f, 1e-4f), "each end reaches half a width on, so joints close");
        check(stroke.vertices[0].v != stroke.vertices[1].v && stroke.vertices[0].u == 0.9f,
              "the two edges take the line shape's two edges");

        ImageGeometry broken;
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const std::vector<Vector2> gappy = {Vector2(0, 0), Vector2(nan, 0), Vector2(5, 5), Vector2(6, 5)};
        ui::appendStroke(broken, gappy, 1.0f, uv);
        check(broken.vertices.size() == 4, "a NaN point is a gap");
    }

    auto device = std::make_shared<StubGraphicsDevice>(StubGraphicsDevice::Options{.size = {800, 600}, .resizable = true});
    input = std::make_shared<ElementInput>();
    engine = makeTestEngine<CameraComponentSystem, RenderComponentSystem>(device, [&](AppOptions& options) {
        options.elementInput = input;
        ui::WidgetKit::registerSystems(options);
    });

    Entity* cameraEntity = newEntity(engine.get(), "camera");
    engine->root()->addChild(std::unique_ptr<GraphNode>(cameraEntity));
    static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>())->camera()->setAspectRatio(800.0f / 600.0f);

    const std::unique_ptr<FontResource> font = makeMsdfTestFont(device.get());
    auto kit = std::make_unique<ui::WidgetKit>(engine.get(), ui::Theme{.font = font.get()});
    const ui::Theme& theme = kit->theme();
    Entity* screen = kit->createScreen()->entity();
    ui::Panel* panel = kit->createPanel(screen, {.title = "Test", .offset = Vector2(20.0f, 30.0f), .width = 300.0f});
    update();

    std::cout << "panel placement\n";
    {
        const auto& corners = panel->frame()->canvasCorners();
        check(near(corners[3].x, 20.0f, 0.01f) && near(corners[3].y, 30.0f, 0.01f),
              "a top-left panel's corner sits at its offset in window points");
        check(near(panel->frame()->calculatedWidth(), 300.0f, 0.01f), "the panel has its width");
    }

    // Outside the block: the radio's callback outlives it, and a later press on the panel fires it.
    int calls = 0;
    int last = -2;
    std::cout << "radio group\n";
    {
        ui::RadioGroup* radio = panel->radioGroup({"One", "Two", "Three"}, 0, [&](const int index) {
            ++calls;
            last = index;
        });
        update();
        update();
        const auto dotShown = [&](const size_t option) {
            return childAt(childAt(radio->entity(), option), 0)->findByName("dot")->enabled();
        };
        check(radio->selected() == 0 && dotShown(0) && !dotShown(1) && !dotShown(2), "the initial selection shows");

        radio->setSelected(1);
        check(radio->selected() == 1 && calls == 0, "setSelected does not fire the callback");
        check(!dotShown(0) && dotShown(1) && !dotShown(2), "only the selected option shows its dot");

        radio->select(2);
        check(calls == 1 && last == 2, "select fires the callback with the index");
        radio->select(2);
        check(calls == 1, "selecting the selected option fires nothing");

        clickAt(centre(childAt(radio->entity(), 0)->findComponent<ElementComponent>()));
        check(radio->selected() == 0 && calls == 2 && last == 0, "a click on an option selects it");
        check(dotShown(0) && !dotShown(1) && !dotShown(2), "and leaves one dot shown");

        radio->setSelected(7);
        check(radio->selected() == -1 && !dotShown(0), "an index out of range selects none");

        const auto& a = childAt(radio->entity(), 0)->findComponent<ElementComponent>()->canvasCorners();
        const auto& b = childAt(radio->entity(), 1)->findComponent<ElementComponent>()->canvasCorners();
        check(b[3].y > a[3].y + theme.rowHeight - 0.5f, "a vertical group stacks its options downward");
    }

    std::cout << "slider\n";
    {
        int calls = 0;
        float last = -1.0f;
        ui::Slider* slider = panel->slider("Value", 10.0f, 20.0f, 15.0f, [&](const float value) {
            ++calls;
            last = value;
        }, {.step = 2.0f});
        update();
        update();
        check(near(slider->value(), 16.0f, 1e-4f), "the initial value snaps to the step from the minimum");
        check(near(slider->valueAt(0.0f), 10.0f, 1e-4f) && near(slider->valueAt(1.0f), 20.0f, 1e-4f),
              "the track's ends are the range's ends");
        check(near(slider->valueAt(-1.0f), 10.0f, 1e-4f) && near(slider->valueAt(2.0f), 20.0f, 1e-4f),
              "a fraction past the track is clamped");
        check(near(slider->valueAt(0.33f), 14.0f, 1e-4f), "a value between steps takes the nearest");
        check(near(slider->fractionOf(15.0f), 0.5f, 1e-4f), "the fraction of the middle value is a half");

        slider->setValue(100.0f);
        check(near(slider->value(), 20.0f, 1e-4f) && calls == 0, "setValue clamps and fires nothing");

        ElementComponent* track = childAt(slider->entity(), 0)->findComponent<ElementComponent>();
        const auto& corners = track->canvasCorners();
        const float y = (corners[0].y + corners[2].y) * 0.5f;
        input->onMouseMove(corners[0].x + 1.0f, y);
        input->onMouseDown(corners[0].x + 1.0f, y, MouseButton::Left);
        check(near(slider->value(), 10.0f, 1e-4f) && calls == 1 && near(last, 10.0f, 1e-4f),
              "a press at the track's left end takes the minimum");
        input->onMouseMove(corners[2].x + 50.0f, y);
        check(near(slider->value(), 20.0f, 1e-4f) && calls == 2, "a drag past the right end takes the maximum");
        input->onMouseUp(corners[2].x + 50.0f, y, MouseButton::Left);
        input->onMouseMove(corners[2].x - 2.0f, y);
        check(calls == 2, "moves after the release change nothing");

        slider->setRange(0.0f, 4.0f);
        check(near(slider->value(), 4.0f, 1e-4f), "a new range clamps the value");
    }

    std::cout << "checkbox\n";
    {
        int calls = 0;
        bool last = false;
        ui::Checkbox* box = panel->checkbox("Enabled", false, [&](const bool on) {
            ++calls;
            last = on;
        });
        update();
        update();
        box->setChecked(true);
        check(box->checked() && calls == 0, "setChecked does not fire the callback");
        clickAt(centre(box->element()));
        check(!box->checked() && calls == 1 && !last, "a click on the row toggles it");
        check(!box->entity()->findByName("check")->enabled(), "an unchecked box hides its mark");
    }

    std::cout << "button\n";
    {
        int clicks = 0;
        ui::Button* button = panel->button("Press", [&]() { ++clicks; });
        update();
        update();
        clickAt(centre(button->element()));
        check(clicks == 1, "a click fires the button");
        button->setEnabled(false);
        clickAt(centre(button->element()));
        button->click();
        check(clicks == 1, "a disabled button does not click");
        check(button->element()->calculatedWidth() < 200.0f, "a button fits its text, not the column");
    }

    std::cout << "table\n";
    {
        ui::Table* table = panel->table(3);
        for (int r = 0; r < 2; ++r) {
            const int row = table->addRow();
            for (int c = 0; c < 3; ++c) {
                table->cell(row, c)->label(c == 0 ? "A much longer cell" : "x");
            }
        }
        update();
        update();
        const float w0 = table->cell(0, 0)->element()->calculatedWidth();
        const float w2 = table->cell(1, 2)->element()->calculatedWidth();
        check(w0 > 10.0f && near(w0, w2, 0.01f), "the columns share the width equally whatever their text");
        check(table->cell(2, 0) == nullptr && table->cell(0, 3) == nullptr, "a cell out of range is null");
    }

    std::cout << "panel height and collapse\n";
    {
        update();
        const float open = panel->frame()->calculatedHeight();
        check(open > theme.titleHeight + 5.0f * theme.rowHeight, "the panel grows with its widgets");
        panel->setCollapsed(true);
        update();
        check(near(panel->frame()->calculatedHeight(), theme.titleHeight, 0.01f), "a collapsed panel is its title bar");
        panel->setCollapsed(false);
        update();
        check(near(panel->frame()->calculatedHeight(), open, 0.01f), "and opens to its height again");
    }

    std::cout << "pointer over the UI\n";
    {
        const Vector2 inside = centre(panel->frame());
        input->onMouseMove(inside.x, inside.y);
        check(engine->pointerOverUi(), "over a panel");
        input->onMouseMove(700.0f, 580.0f);
        check(!engine->pointerOverUi(), "over the scene");

        SDL_Event press{};
        press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        press.button.button = SDL_BUTTON_LEFT;
        press.button.x = inside.x;
        press.button.y = inside.y;
        check(input->handleEvent(press), "a press on a panel stops there (the devices do not get it)");
        SDL_Event release = press;
        release.type = SDL_EVENT_MOUSE_BUTTON_UP;
        input->handleEvent(release);
        press.button.x = 700.0f;
        press.button.y = 580.0f;
        check(!input->handleEvent(press), "a press on the scene goes on to the devices");
        release.button.x = 700.0f;
        release.button.y = 580.0f;
        input->handleEvent(release);
    }

    std::cout << "chart\n";
    {
        ui::Panel* plots = kit->createPanel(screen, {.title = "Plots", .corner = ui::PanelCorner::BottomLeft,
                                                     .offset = Vector2(20.0f, 20.0f), .width = 320.0f});
        ui::Chart* chart = plots->chart({.height = 120.0f, .x = {.label = "s", .min = 0.0, .max = 10.0},
                                         .y = {.min = 0.0, .max = 1.0}});
        ui::ChartSeries* line = chart->addLine("speed", Color(0.3f, 0.8f, 0.4f, 1.0f), 2.0f);
        ui::ChartSeries* area = chart->addArea("band", Color(0.9f, 0.6f, 0.2f, 0.4f));
        ui::ChartSeries* bars = chart->addBars("lift", chart->nextColor(), 0.5f);
        ui::ChartSeries* empty = chart->addLine("empty", chart->nextColor());
        std::vector<float> x;
        std::vector<float> y;
        std::vector<float> low;
        for (int i = 0; i <= 10; ++i) {
            x.push_back(static_cast<float>(i));
            y.push_back(static_cast<float>(i) * 0.1f);
            low.push_back(0.0f);
        }
        line->setData(x, y);
        area->setData(x, y, low);
        bars->setData(x, y);
        update();
        update();

        const Vector2 plot = chart->plotSize();
        check(plot.x > 200.0f && plot.x < 320.0f && plot.y > 60.0f && plot.y < 120.0f,
              "the plot takes the column's width less the tick labels, and the height less the x row");
        const Vector2 corner = chart->toPlot(10.0, 1.0);
        check(near(corner.x, plot.x, 1e-3f) && near(corner.y, plot.y, 1e-3f), "the ranges' ends are the plot's corner");
        check(line->element()->mesh().vertices.size() == 40, "a line of 11 points: ten quads");
        check(area->element()->mesh().indices.size() == 60, "an area: a quad between each two points");
        check(bars->element()->mesh().vertices.size() == 44, "bars: one each");
        check(!empty->element()->entity()->enabledLocal(), "a series with no data is hidden (an empty mesh would draw a quad)");

        const uint64_t version = line->element()->meshVersion();
        y[5] = std::numeric_limits<float>::quiet_NaN();
        line->setData(x, y);
        update();
        check(line->element()->meshVersion() != version && line->element()->mesh().vertices.size() == 32,
              "new data, a new mesh; a NaN drops the segments on each side");

        line->setVisible(false);
        update();
        check(!line->element()->entity()->enabledLocal(), "a hidden series draws nothing");
        line->setVisible(true);

        chart->setXRange(0.0, 5.0);
        y[5] = 0.5f;
        line->setData(x, y);
        chart->fitY(0.0);
        check(near(static_cast<float>(chart->yAxis().min), 0.0f, 1e-5f) &&
              near(static_cast<float>(chart->yAxis().max), 0.5f, 1e-5f),
              "fitY: the data inside the x range, the area's and bars' baseline included");
        update();
        check(near(chart->toPlot(5.0, 0.5).x, chart->plotSize().x, 1e-3f), "a new range moves the points");

        // Inverted X axis fitY.
        chart->setXRange(5.0, 0.0);
        chart->fitY(0.0);
        check(near(static_cast<float>(chart->yAxis().max), 0.5f, 1e-5f),
              "fitY handles inverted x ranges");
    }

    std::cout << "clear shrinks panel and destroyed chart series is safe\n";
    {
        ui::Panel* p = kit->createPanel(screen, {.title = "Shrink"});
        ui::Chart* c = p->chart({.height = 80.0f});
        ui::ChartSeries* s = c->addLine("s", c->nextColor());
        update();
        update();
        const float fullHeight = p->frame()->height();
        // Destroying the chart entity directly must null series->_element so setColor stays safe.
        c->entity()->destroy();
        s->setColor(Color(1.0f, 0.0f, 0.0f, 1.0f));
        p->clear();
        update();
        update();
        check(p->frame()->height() < fullHeight, "clearing a panel's content shrinks its frame");
        kit->destroyPanel(p);
    }

    std::cout << "destruction\n";
    {
        ui::Panel* other = kit->createPanel(screen, {.title = "Other"});
        other->label("gone");
        update();
        Entity* frame = other->frame()->entity();
        check(frame->parent() == screen, "a panel's frame is on its screen");
        kit->destroyPanel(other);
        bool found = false;
        for (const auto& child : screen->children()) {
            found |= child.get() == frame;
        }
        check(!found, "destroying a panel takes its frame off the screen");
        kit.reset();
        update();
    }

    return finish("widget-kit");
}

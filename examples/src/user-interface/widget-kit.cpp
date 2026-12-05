// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.12.2026
//
// An original scene: upstream has no counterpart, its tool panels being DOM widgets outside the
// engine. It shows the widget kit (framework/ui) over a scene the mouse orbits:
//
//   - "Widgets": every widget the kit has, wired to the scene (the slider spins the shapes, the
//     checkbox hides them, the radio group colours them, the button resets them).
//   - "Imagery": an imagery switcher like visutwin-geo's, a radio list and a count.
//   - A HUD with no title bar: status dots, a progress bar, a table and an image.
//   - "Telemetry": charts of signals over the last ten seconds (lines, a shaded band, a legend
//     and a note at a data point) and of bars.
//
// A press on a panel is the panel's (the camera does not orbit), and the HUD says whether the
// pointer is over the UI (Engine::pointerOverUi).
//
#include <array>
#include <cmath>
#include <cstdio>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "exampleApp.h"
#include "extras/script/cameraControls.h"
#include "framework/assets/asset.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/handlers/fontResource.h"
#include "framework/ui/chart.h"
#include "framework/ui/widgets.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

constexpr int WINDOW_WIDTH = 1280;
constexpr int WINDOW_HEIGHT = 720;

namespace
{
    const std::array<Color, 3> kShapeColors = {Color(0.85f, 0.35f, 0.25f, 1.0f), Color(0.3f, 0.7f, 0.4f, 1.0f),
                                               Color(0.3f, 0.5f, 0.9f, 1.0f)};
    const Color kGood(0.3f, 0.85f, 0.4f, 1.0f);
    const Color kWarn(0.95f, 0.7f, 0.2f, 1.0f);
    const Color kIdle(0.5f, 0.52f, 0.56f, 1.0f);
}

class WidgetKitExample final: public ExampleApp
{
public:
    WidgetKitExample()
        : ExampleApp({.width = WINDOW_WIDTH, .height = WINDOW_HEIGHT}) {}

protected:
    void configure(AppOptions& options) override
    {
        registerUi(options);
        ui::WidgetKit::registerSystems(options, false);
    }

    bool create() override
    {
        _fontAsset = std::make_unique<Asset>("font", AssetType::FONT, assetPath("fonts/roboto-regular.json"));
        _boldAsset = std::make_unique<Asset>("bold", AssetType::FONT, assetPath("fonts/roboto-bold.json"));
        _imageAsset = std::make_unique<Asset>("landscape", AssetType::TEXTURE, assetPath("ui/landscape.png"));
        auto* font = _fontAsset->resourceAs<FontResource>();
        auto* bold = _boldAsset->resourceAs<FontResource>();
        if (!font || !bold) {
            spdlog::error("Failed to load the Roboto fonts");
            return false;
        }

        createScene();

        _kit = std::make_unique<ui::WidgetKit>(engine(), ui::Theme{.font = font, .boldFont = bold});
        Entity* screen = _kit->createScreen()->entity();
        createWidgetsPanel(screen);
        createImageryPanel(screen);
        createHud(screen);
        createTelemetry(screen);
        return true;
    }

    void update(const float dt) override
    {
        _time += dt;
        for (size_t i = 0; i < _shapes.size(); ++i) {
            _shapes[i]->setLocalEulerAngles(0.0f, _time * _speed * 60.0f + static_cast<float>(i) * 40.0f, 0.0f);
        }

        // A download that takes six seconds and starts again two seconds after it ends.
        const float download = std::fmod(_time, 8.0f) / 6.0f;
        _progress->setFraction(download);
        _downloadDot->setColor(download < 1.0f ? kWarn : kGood);
        _downloadDot->setText(download < 1.0f ? "Downloading tiles" : "Tiles up to date");

        const bool overUi = engine()->pointerOverUi();
        _pointerDot->setColor(overUi ? kGood : kIdle);
        _pointerDot->setText(overUi ? "Pointer over the UI" : "Pointer over the scene");

        updateTelemetry();

        char fps[32];
        std::snprintf(fps, sizeof(fps), "%.0f", dt > 0.0f ? 1.0f / dt : 0.0f);
        _fpsCell->setText(fps);
    }

    void destroy() override
    {
        // The panels draw with the kit's texture and the fonts: they go first.
        _kit.reset();
    }

private:
    void createScene()
    {
        Entity* camera = createCamera(Vector3(0.0f, 2.0f, 7.0f));
        if (auto* component = camera->findComponent<CameraComponent>()) {
            component->camera()->setClearColor(Color(0.12f, 0.13f, 0.16f, 1.0f));
        }
        addOrbitControls(camera, Vector3(0.0f, 0.5f, 0.0f));
        createDirectionalLight(Vector3(45.0f, 30.0f, 0.0f));

        const std::array<const char*, 3> types = {"box", "sphere", "cone"};
        for (size_t i = 0; i < types.size(); ++i) {
            auto material = std::make_shared<StandardMaterial>();
            material->setDiffuse(kShapeColors[i]);
            _materials.push_back(material);
            _shapes.push_back(createPrimitive(types[i], material.get(),
                                              Vector3(static_cast<float>(i) * 2.0f - 2.0f, 0.5f, 0.0f)));
        }
        _groundMaterial = std::make_shared<StandardMaterial>();
        _groundMaterial->setDiffuse(Color(0.3f, 0.32f, 0.36f, 1.0f));
        createPrimitive("plane", _groundMaterial.get(), Vector3(0.0f, 0.0f, 0.0f), Vector3(10.0f, 1.0f, 10.0f));
    }

    void createWidgetsPanel(Entity* screen)
    {
        ui::Panel* panel = _kit->createPanel(screen, {.title = "Widgets", .offset = Vector2(16.0f, 16.0f),
                                                      .width = 310.0f});
        panel->label("Drag the title bar to move the panel; click it to collapse.", {.wrap = true});
        panel->separator();

        _spin = panel->slider("Spin", 0.0f, 3.0f, _speed, [this](const float value) { _speed = value; });
        panel->slider("Steps", 0.0f, 10.0f, 4.0f, {}, {.step = 1.0f, .format = "%.0f"});
        panel->checkbox("Show shapes", true, [this](const bool on) {
            for (Entity* shape : _shapes) {
                shape->setEnabled(on);
            }
        });

        panel->label("Colour", {.color = _kit->theme().mutedText});
        _colours = panel->radioGroup({"Warm", "Natural", "Cool"}, 0, [this](const int index) { recolour(index); },
                                     Orientation::Horizontal);

        panel->separator();
        panel->label("[color=\"#66ccff\"]Coloured[/color] text and [color=\"#ffaa44\"]markup[/color]",
                     {.markup = true});

        ui::Container* buttons = panel->row();
        buttons->button("Reset", [this]() {
            _speed = 1.0f;
            _spin->setValue(_speed);
            _colours->setSelected(0);
            recolour(0);
        });
        _counterButton = buttons->button("Clicked 0", [this]() {
            ++_clicks;
            _counterButton->setText("Clicked " + std::to_string(_clicks));
        });
        ui::Button* disabled = buttons->button("Disabled");
        disabled->setEnabled(false);

        ui::Container* same = panel->row();
        same->label("Same line:");
        same->statusDot(kGood, "on");
        same->statusDot(kWarn, "busy");
        same->separator();
        same->progressBar(0.65f);
    }

    void createImageryPanel(Entity* screen)
    {
        ui::Panel* panel = _kit->createPanel(screen, {.title = "Imagery", .corner = ui::PanelCorner::TopRight,
                                                      .offset = Vector2(16.0f, 16.0f), .width = 200.0f});
        const std::vector<std::string> presets = {"OpenStreetMap", "OpenTopoMap", "Esri Dark Gray", "Debug Colorize"};
        panel->radioGroup(presets, 0, [](const int index) { spdlog::info("Imagery: preset {}", index); });
        panel->separator();
        panel->label("Overlays: 1", {.color = _kit->theme().mutedText});
    }

    void createHud(Entity* screen)
    {
        ui::Panel* hud = _kit->createPanel(screen, {.corner = ui::PanelCorner::BottomRight,
                                                    .offset = Vector2(16.0f, 16.0f), .width = 300.0f,
                                                    .titleBar = false, .opacity = 0.75f});
        _pointerDot = hud->statusDot(kIdle, "");
        _downloadDot = hud->statusDot(kWarn, "");
        _progress = hud->progressBar();

        ui::Table* table = hud->table(2);
        const std::array<std::array<const char*, 2>, 3> rows = {{{"Input", "Value"}, {"Frames per second", ""},
                                                                 {"Shapes", "3"}}};
        for (size_t r = 0; r < rows.size(); ++r) {
            const int row = table->addRow();
            for (int c = 0; c < 2; ++c) {
                ui::Label* cell = table->cell(row, c)->label(rows[r][static_cast<size_t>(c)], {.bold = r == 0});
                if (r == 1 && c == 1) {
                    _fpsCell = cell;
                }
            }
        }
        hud->separator();
        ui::Container* imageRow = hud->row();
        imageRow->image(_imageAsset->resourceAs<Texture>(), 96.0f, 54.0f);
        imageRow->label("An image widget");
    }

    void createTelemetry(Entity* screen)
    {
        ui::Panel* panel = _kit->createPanel(screen, {.title = "Telemetry", .corner = ui::PanelCorner::BottomLeft,
                                                      .offset = Vector2(16.0f, 16.0f), .width = 360.0f});
        _signals = panel->chart({.height = 165.0f, .x = {.label = "s"}, .y = {.label = "m/s", .min = -1.6, .max = 1.6},
                                 .legend = ui::ChartLegend::Below});
        _tolerance = _signals->addArea("tolerance", Color(0.3f, 0.5f, 0.9f, 0.25f));
        _measured = _signals->addLine("measured", kShapeColors[0], 2.0f);
        _target = _signals->addLine("target", Color(0.85f, 0.87f, 0.9f, 0.8f), 1.0f);

        _beats = panel->chart({.height = 90.0f, .x = {.label = "beat", .grid = false}, .y = {.min = 0.0, .max = 140.0},
                               .legend = ui::ChartLegend::None});
        _lift = _beats->addBars("lift", Color(0.95f, 0.7f, 0.2f, 0.7f), 0.7f);
        _hover = _beats->addLine("", kGood, 1.0f);
    }

    void updateTelemetry()
    {
        constexpr float kWindow = 10.0f;
        const float value = std::sin(_time * 1.7f) * _speed * 0.9f + 0.15f * std::sin(_time * 7.3f);
        _times.push_back(_time);
        _values.push_back(value);
        while (!_times.empty() && _times.front() < _time - kWindow) {
            _times.pop_front();
            _values.pop_front();
        }
        std::vector<float> times(_times.begin(), _times.end());
        std::vector<float> measured(_values.begin(), _values.end());
        std::vector<float> target;
        std::vector<float> upper;
        std::vector<float> lower;
        for (const float t : times) {
            const float goal = std::sin(t * 1.7f) * _speed * 0.9f;
            target.push_back(goal);
            upper.push_back(goal + 0.25f);
            lower.push_back(goal - 0.25f);
        }
        _measured->setData(times, measured);
        _target->setData(times, target);
        _tolerance->setData(times, upper, lower);
        const float start = std::max(_time - kWindow, 0.0f);
        _signals->setXRange(start, start + kWindow);

        // The peak so far in the window, noted where it is.
        const auto peak = std::max_element(measured.begin(), measured.end());
        _signals->clearAnnotations();
        if (peak != measured.end()) {
            char text[32];
            std::snprintf(text, sizeof(text), "peak %.2f", *peak);
            const auto index = static_cast<size_t>(peak - measured.begin());
            _signals->annotate(times[index], *peak, text, kWarn);
        }

        std::vector<float> beats;
        std::vector<float> lift;
        for (int i = 0; i < 12; ++i) {
            beats.push_back(static_cast<float>(i + 1));
            lift.push_back(100.0f + 30.0f * std::sin(_time + static_cast<float>(i) * 0.6f));
        }
        _lift->setData(beats, lift);
        const std::array<float, 2> hoverX = {0.0f, 13.0f};
        const std::array<float, 2> hoverY = {100.0f, 100.0f};
        _hover->setData(hoverX, hoverY);
        _beats->setXRange(0.3, 12.7);
    }

    void recolour(const int scheme)
    {
        for (size_t i = 0; i < _materials.size(); ++i) {
            const Color& base = kShapeColors[(i + static_cast<size_t>(scheme)) % kShapeColors.size()];
            _materials[i]->setDiffuse(base);
        }
    }

    std::unique_ptr<Asset> _fontAsset;
    std::unique_ptr<Asset> _boldAsset;
    std::unique_ptr<Asset> _imageAsset;
    std::unique_ptr<ui::WidgetKit> _kit;
    std::vector<std::shared_ptr<StandardMaterial>> _materials;
    std::shared_ptr<StandardMaterial> _groundMaterial;
    std::vector<Entity*> _shapes;
    ui::Slider* _spin = nullptr;
    ui::RadioGroup* _colours = nullptr;
    ui::Button* _counterButton = nullptr;
    ui::StatusDot* _pointerDot = nullptr;
    ui::StatusDot* _downloadDot = nullptr;
    ui::ProgressBar* _progress = nullptr;
    ui::Label* _fpsCell = nullptr;
    ui::Chart* _signals = nullptr;
    ui::Chart* _beats = nullptr;
    ui::ChartSeries* _measured = nullptr;
    ui::ChartSeries* _target = nullptr;
    ui::ChartSeries* _tolerance = nullptr;
    ui::ChartSeries* _lift = nullptr;
    ui::ChartSeries* _hover = nullptr;
    std::deque<float> _times;
    std::deque<float> _values;
    float _speed = 1.0f;
    float _time = 0.0f;
    int _clicks = 0;
};

VISUTWIN_EXAMPLE_MAIN(WidgetKitExample)

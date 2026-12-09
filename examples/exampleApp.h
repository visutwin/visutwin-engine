// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.08.2026
//
// Common host for the example applications: window, device, engine, frame loop and teardown,
// so an example file holds only its scene and compiles for either backend without an #ifdef.
//
//     class MyExample final: public ExampleApp
//     {
//     public:
//         MyExample(): ExampleApp({.width = 1280}) {}
//     protected:
//         bool create() override { ...; return true; }
//         void update(float dt) override { ...; }
//     };
//     VISUTWIN_EXAMPLE_MAIN(MyExample)
//
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>

#include "core/math/color.h"
#include "core/shape/boundingBox.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "framework/appOptions.h"
#include "framework/engine.h"
#include "framework/entity.h"
// The component systems ExampleApp registers: addComponent<T>() needs the system header.
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/light/lightComponent.h"
#include "framework/components/light/lightComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/components/script/scriptComponent.h"
#include "framework/components/script/scriptComponentSystem.h"
#include "framework/components/screen/screenComponent.h"
#include "core/log.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "scene/constants.h"

namespace visutwin::canvas
{
    class CameraControls;
    class ElementInput;
    class MiniStats;
    struct FontResource;

    /// Window and host configuration, from the derived example's constructor. The window title
    /// is derived from the example's category and name (ExampleApp::title).
    struct ExampleOptions
    {
        int width = 900;
        int height = 700;

        bool debugLogging = true;

        /// MiniStatsOptions::statPresets for the performance HUD ("gsplats").
        std::vector<std::string> miniStatsPresets;

        /// A multisampled back buffer; off for an example that antialiases its own scene target
        /// or draws gaussian splats, as its upstream counterpart.
        bool antialias = true;
        /// An HDR back buffer where the display has headroom (DisplayFormat::HDR); then
        /// device->isHdr() says it is used.
        bool hdrDisplay = false;
    };

    /// Which UI component systems ExampleApp::registerUi adds.
    struct UiSystems
    {
        bool screen = true;
        bool button = false;
    };

    /// The settings of a `screen` component; the defaults are what nearly every UI example uses.
    struct ScreenOptions
    {
        Vector2 referenceResolution = Vector2(1280.0f, 720.0f);
        ScreenScaleMode scaleMode = ScreenScaleMode::Blend;
        float scaleBlend = 0.5f;
        bool screenSpace = true;
        std::optional<int> priority;
    };

    /**
     * @brief Base class for the example applications: window, graphics device,
     *        engine, and frame loop.
     *
     * Hooks run in order: configure() → create() → [update() → preRender() → postRender()]*
     * → destroy(). Only create() is mandatory.
     */
    class MeshInstance;

    class ExampleApp
    {
    public:
        virtual ~ExampleApp();

        ExampleApp(const ExampleApp&) = delete;
        ExampleApp& operator=(const ExampleApp&) = delete;

        /// Runs the example to completion. Returns 0 on a clean exit, -1 when setup failed.
        int run();

    protected:
        explicit ExampleApp(ExampleOptions options);

        // ── Hooks ────────────────────────────────────────────────────────────

        /// Adjusts the device options before the device is created (an XR runtime's needs).
        virtual void configureDevice(GraphicsDeviceOptions& options) { (void)options; }

        /// Registers component systems beyond the default four. Called before Engine::init.
        virtual void configure(AppOptions& options) { (void)options; }

        /// Builds the scene. Return false to abort startup, after logging the reason.
        virtual bool create() = 0;

        /// Per-frame work, called before Engine::update.
        virtual void update(float dt) { (void)dt; }

        /// Per-frame work between Engine::update and Engine::render.
        virtual void preRender() {}

        /// Per-frame work that observes the rendered frame, after Engine::render.
        virtual void postRender() {}

        /// Handles an SDL event. Return true to consume it; the rest reaches the default bindings
        /// (Esc, and addOrbitControls' zoom and reset).
        virtual bool onEvent(const SDL_Event& event) { (void)event; return false; }

        /// Releases anything holding the engine or the device, while both are alive. Also runs
        /// when create() fails, so it must tolerate a partially built scene.
        virtual void destroy() {}

        // ── Services ─────────────────────────────────────────────────────────

        [[nodiscard]] Engine* engine() const { return _engine.get(); }

        /// The engine's owning pointer, for APIs that take a shared_ptr<Engine>.
        [[nodiscard]] const std::shared_ptr<Engine>& enginePtr() const { return _engine; }
        [[nodiscard]] const std::shared_ptr<Scene>& scene() const { return _engine->scene(); }
        [[nodiscard]] Entity* root() const { return _engine->root(); }
        [[nodiscard]] const std::shared_ptr<GraphicsDevice>& device() const { return _device; }
        [[nodiscard]] SDL_Window* window() const { return _window; }

        /// The backend in use (VISUTWIN_BACKEND overrides the default).
        [[nodiscard]] Backend backend() const { return _backend; }

        /// Seconds since the first frame.
        [[nodiscard]] float elapsedTime() const { return _elapsed; }

        /// The example's id, "<category>/<name>", defined by the build.
        [[nodiscard]] static std::string exampleId();

        /// The window title, "<Category> › <Name>" as upstream's example browser spells it.
        [[nodiscard]] static std::string title();

        /// A kebab-case name in upstream's browser spelling ("a-o" -> "AO").
        [[nodiscard]] static std::string displayName(std::string_view kebab);

        /// Ends the frame loop after the current frame.
        void quit() { _running = false; }

        /// The window size the example asked for, in points; known before the first frame.
        [[nodiscard]] int windowWidth() const { return _options.width; }
        [[nodiscard]] int windowHeight() const { return _options.height; }

        /// Absolute path to a shared asset, e.g. assetPath("models/fox.glb").
        [[nodiscard]] static std::string assetPath(std::string_view relative);

        // ── Scene helpers ────────────────────────────────────────────────────

        /// A camera entity under the root at `position`, rotated by `eulerAngles` (degrees).
        Entity* createCamera(const Vector3& position, const Vector3& eulerAngles = Vector3(0.0f, 0.0f, 0.0f));

        /// Attaches CameraControls to `camera` orbiting `focusPoint`, with wheel/pinch zoom and
        /// the R reset key. The script stays owned by the entity.
        CameraControls* addOrbitControls(Entity* camera, const Vector3& focusPoint = Vector3(0.0f, 0.0f, 0.0f));

        /// A procedural-primitive entity ("box", "sphere", ...) with `material` under the root.
        Entity* createPrimitive(const char* type, Material* material,
                                const Vector3& position = Vector3(0.0f, 0.0f, 0.0f),
                                const Vector3& scale = Vector3(1.0f, 1.0f, 1.0f),
                                const std::vector<int>& layers = {});

        /// World AABB over every mesh instance of `entity` and its descendants; a half-unit box at
        /// the entity's position when it has none.
        static BoundingBox entityBounds(Entity* entity);

        /// From configure(): the screen, element and (optionally) button systems and the element
        /// input. Registered where called, so system order is kept.
        void registerUi(AppOptions& options, UiSystems systems = {});

        /// A screen entity parented to the root, configured as `options` says.
        ScreenComponent* createScreen(const ScreenOptions& options = {});

        /// A directional light entity under the root, aimed by `eulerAngles` (degrees). Shadows
        /// default off, as LightComponent's.
        Entity* createDirectionalLight(const Vector3& eulerAngles,
                                       const Color& color = Color(1.0f, 1.0f, 1.0f, 1.0f),
                                       float intensity = 1.0f,
                                       bool castShadows = false);

    private:
        // Mesh instances VISUTWIN_GPU_CULL turned GPU culling on for (for the CPU_STATS report).
        std::vector<MeshInstance*> _gpuCulledInstances;

        bool initWindow();
        bool initEngine();
        void handleEvent(const SDL_Event& event);
        void shutdown();
        void createUiCamera();
        void syncUiCamera();

        ExampleOptions _options;

        SDL_Window* _window = nullptr;
        SDL_Renderer* _renderer = nullptr;
        Backend _backend = Backend::Metal;

        std::shared_ptr<GraphicsDevice> _device;
        std::shared_ptr<Engine> _engine;

        CameraControls* _cameraControls = nullptr;

        // VISUTWIN_MOTION_VECTORS=2: the first camera's motion-vector map over the window.
        std::shared_ptr<class MotionVectorPreviewPass> _motionVectorPreview;

        // Kept from registerUi; the engine borrows it.
        std::shared_ptr<ElementInput> _elementInput;

        // The performance HUD every example shows.
        std::unique_ptr<MiniStats> _miniStats;
        std::shared_ptr<FontResource> _hudRegularFont;
        std::shared_ptr<FontResource> _hudBoldFont;
        // Draws the UI layer (the HUD) when no camera of the example does; enabled only then.
        Entity* _uiCamera = nullptr;

        bool _running = true;
        float _elapsed = 0.0f;
    };
}

/// The example's category and name, defined by VISUTWIN_EXAMPLE_MAIN from its target's
/// definitions so the harness itself is compiled once for every example.
extern const char* const visutwinExampleCategory;
extern const char* const visutwinExampleName;

/// Generates the example's main(). Keep it at file scope, after the class.
#define VISUTWIN_EXAMPLE_MAIN(ExampleClass)                                  \
    const char* const visutwinExampleCategory = VISUTWIN_EXAMPLE_CATEGORY;   \
    const char* const visutwinExampleName = VISUTWIN_EXAMPLE_NAME;           \
    int main(int, char**)                                                    \
    {                                                                        \
        ExampleClass app;                                                    \
        return app.run();                                                    \
    }

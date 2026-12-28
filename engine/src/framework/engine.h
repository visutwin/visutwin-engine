// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.07.2025
//
#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <vector>
#include <SDL3/SDL.h>

#include "appOptions.h"
#include "platform/graphics/graphicsDevice.h"
#include "scene/scene.h"
#include "scene/renderer/forwardRenderer.h"
#include "scene/shader-lib/shaderSourceWatcher.h"
#include "applicationStats.h"
#include "constants.h"
#include "entityId.h"
#include "sceneRegistry.h"
#include "assets/assetRegistry.h"
#include "bundles/bundleRegistry.h"
#include "handlers/resourceLoader.h"
#include "i18n/i18n.h"
#include "platform/input/controller.h"
#include "platform/input/gamePads.h"
#include "platform/input/keyboard.h"
#include "platform/input/mouse.h"
#include "platform/input/touchDevice.h"
#include "script/scriptRegistry.h"

namespace visutwin::canvas
{
    class PhysicsWorld;
    class ComponentSystemRegistry;
    class ComponentRegistry;

    /// The options of Engine::precompile.
    struct PrecompileOptions
    {
        /// Build only for what the cameras see, not everything in their layers.
        bool frustumCulling = false;
    };

    /// What an Engine::precompile did.
    struct PrecompileStats
    {
        int programs = 0;       ///< Slang programs it compiled on compile threads (chunk overrides)
        int shaders = 0;        ///< shaders it created
        int pipelines = 0;      ///< render pipelines it asked to build
        double frameTime = 0.0; ///< milliseconds of the frame that started it
        double time = 0.0;      ///< milliseconds until every pipeline had built
    };

    /**
     * @brief Central application orchestrator managing scenes, rendering, input, and resource loading.
     * @ingroup group_framework_ecs
     */
    class Engine : public EventHandler, public std::enable_shared_from_this<Engine>
    {
    public:
        explicit Engine(SDL_Window* window);

        virtual ~Engine();

        void init(const AppOptions& appOptions);

        void destroy();

        void start();

        const std::shared_ptr<Scene>& scene() const { return _scene; }

        /// This engine's live components, a creation-ordered list per type.
        ComponentRegistry& components() const { return *_components; }
        const std::shared_ptr<GraphicsDevice>& graphicsDevice() const { return _graphicsDevice; }
        const std::shared_ptr<ForwardRenderer>& renderer() const { return _renderer; }

        /// The XR manager the application supplied (AppOptions::xr), or null.
        const std::shared_ptr<XrManager>& xr() const { return _xr; }

        /// Per-frame CPU timings and counts, read by the HUD.
        const std::shared_ptr<ApplicationStats>& stats() const { return _stats; }

        // Controls how the canvas fills the window and resizes when the window changes
        void setCanvasFillMode(FillMode mode, int width = 0, int height = 0);

        // Change the resolution of the canvas
        void setCanvasResolution(ResolutionMode mode, int width = 0, int height = 0);

        // Resize the application's canvas
        std::pair<int, int> resizeCanvas(int width = 0, int height = 0);

        // Matches the device to the canvas; call on window resize.
        void updateCanvasSize();

        /**
         * One variable-timestep frame. `dt` is clamped to [0, maxDeltaTime()] and multiplied by
         * timeScale() before anything (systems, scripts, the fixed-update accumulator) sees it.
         */
        void update(float dt);

        /// Multiplier on every frame's step; 0 freezes what advances with time but scripts still run
        /// with dt 0, so gameplay needs its own pause. Physics alone: RigidBodyComponentSystem::setTimeScale.
        float timeScale() const { return _timeScale; }
        void setTimeScale(float scale) { _timeScale = scale; }

        /// The longest frame time update() passes on, in seconds (0.1 by default).
        float maxDeltaTime() const { return _maxDeltaTime; }
        void setMaxDeltaTime(float seconds) { _maxDeltaTime = seconds; }

        /// The sum of every update's step after clamp and scale. Code advancing with the world elsewhere
        /// takes its step as the difference since it last looked, so it pauses with the world.
        double updatedTime() const { return _updatedTime; }

        void fixedUpdate(float fixedDt);

        void inputUpdate(float dt);

        void render();

        /**
         * Builds the shaders and pipelines the next frame needs on compile threads instead of in its
         * draws. Renders nothing (the update runs) until everything is built. Covers the cameras'
         * layers, off screen too unless `frustumCulling`. Fires "precompile:start", "precompile:progress"
         * (float) and "precompile:end" (PrecompileStats); `onDone` gets the same statistics, also when
         * the engine is destroyed first or a handler throws (the exception leaves render()). A call
         * during a precompile joins it.
         */
        void precompile(const PrecompileOptions& options = {},
            std::function<void(const PrecompileStats&)> onDone = {});
        [[nodiscard]] bool precompiling() const { return _precompile != nullptr; }

        /**
         * From the second rendered frame on, a draw whose shader program or pipeline is still
         * building is left out until it is built, instead of stalling the frame (on by default).
         * A camera opts out with Camera::setDeferUnreadyDraws(false), as do one-shot shadows,
         * offline work and quad passes; the frame statistics count the draws left out.
         */
        void setDeferUnreadyDraws(const bool value) { _deferUnreadyDraws = value; }
        [[nodiscard]] bool deferUnreadyDraws() const { return _deferUnreadyDraws; }

        /// Blocks until the next frame can begin; call before polling input (AGENTS.md, input latency).
        void waitForNextFrame();

        // Fixed timestep configuration
        float fixedDeltaTime() const { return _fixedDeltaTime; }
        void setFixedDeltaTime(float dt) { _fixedDeltaTime = dt; }

        int maxFixedSubSteps() const { return _maxFixedSubSteps; }
        void setMaxFixedSubSteps(int n) { _maxFixedSubSteps = n; }

        // Interpolation alpha (0..1) between the last two fixed-update states.
        float fixedTimeAlpha() const { return _fixedTimeAlpha; }

        Entity* root() const { return _root.get(); }

        /// The live entity of this engine's hierarchy with this id, or null.
        Entity* entityById(EntityId id) const;

        /// The entity at an Entity::path under the root (empty is the root), or null.
        Entity* entityByPath(std::string_view path) const;

        std::shared_ptr<ScriptRegistry> scripts() const { return _scripts; }

        std::shared_ptr<ComponentSystemRegistry> systems() const { return _systems; }

        SDL_Window* sdlWindow() const { return _window; }

        /// The canvas size in POINTS (the UI's and mouse's units) when there is a window, otherwise
        /// the device's size.
        std::pair<int, int> canvasSize() const;

        I18n* i18n() const { return _i18n.get(); }

        BatchManager* batcher() { return _batcher.get(); }

        /// Null when the application supplied none. inputUpdate ends each device's frame, so the edge
        /// queries describe the frame that just ran.
        Keyboard* keyboard() const { return _keyboard.get(); }
        Mouse* mouse() const { return _mouse.get(); }
        TouchDevice* touch() const { return _touch.get(); }
        GamePads* gamepads() const { return _gamepads.get(); }
        Controller* controller() const { return _controller.get(); }
        /// Null when the application supplied none.
        ElementInput* elementInput() const { return _elementInput.get(); }

        /// Whether the pointer is over, or holding, an element that takes input, as of the last
        /// pointer event: what decides that a press or a drag is the UI's, not the scene's.
        [[nodiscard]] bool pointerOverUi() const;

        /// Feeds one SDL event to every input device and the UI: the application forwards what it polls.
        void handleInputEvent(const SDL_Event& event);

        /// Null when the application supplied none.
        PhysicsWorld* physicsWorld() const { return _physicsWorld.get(); }

        /** Async loader: one background I/O thread, callbacks on the main thread. */
        const std::shared_ptr<ResourceLoader>& loader() const { return _loader; }

        const std::shared_ptr<AssetRegistry>& assets() const { return _assets; }

        /// What update() hands every phase for a measured frame time; public so an app's own hook
        /// advances on the same clock.
        float effectiveDeltaTime(float rawDt) const;

    protected:
        virtual double processTimestamp(double timestamp) { return timestamp; }

    private:
        friend MakeTickCallback makeTick(const std::shared_ptr<Engine>& engine);

        static std::unordered_map<std::string, std::shared_ptr<Engine>> _engines;

        void renderComposition();

        struct PrecompileState
        {
            PrecompileOptions options;
            bool started = false;
            bool sceneStarted = false;   // the frame graph precompiled, with the programs compiling
            bool sceneRetry = false;     // it skipped variants of programs still compiling
            int total = 0;
            int done = -1;
            float progress = -1.0f;
            std::chrono::steady_clock::time_point startTime;
            PrecompileStats stats;
            std::vector<std::function<void(const PrecompileStats&)>> callbacks;
        };
        std::unique_ptr<PrecompileState> _precompile;
        // True while the precompile renders nothing.
        bool precompileFrame();
        void precompileScene(const PrecompileOptions& options);
        void precompileScenePass(PrecompileState& state);
        void finishPrecompile();
        // Starts compiling the Slang programs the scene's materials need; returns how many.
        int requestScenePrograms();

        void tick();

        void initDefaultMaterial();

        void initProgramLibrary();

        // VISUTWIN_SHADER_WATCH: reloads what a shader source change touched.
        void pollShaderSources();


        void fillFrameStatsBasic(double now, float dt, float ms);

        void fillFrameStats();

        std::shared_ptr<GraphicsDevice> _graphicsDevice;

        // Before the root, so it outlives the components the root's teardown destroys.
        std::unique_ptr<ComponentRegistry> _components;

        std::unique_ptr<Entity> _root;
        std::shared_ptr<ForwardRenderer> _renderer;

        std::shared_ptr<Scene> _scene;

        std::shared_ptr<ComponentSystemRegistry> _systems;

        void* _frameRequestId = nullptr;
        float _timeScale = 1.0f;
        float _maxDeltaTime = 0.1f;

        long _frame = 0;

        bool _autoRender = true;

        std::shared_ptr<ApplicationStats> _stats;

        std::shared_ptr<ResourceLoader> _loader;
        std::shared_ptr<AssetRegistry> _assets;
        std::shared_ptr<BundleRegistry> _bundles;
        std::shared_ptr<SceneRegistry> _scenes;
        std::shared_ptr<ScriptRegistry> _scripts;
        std::shared_ptr<I18n> _i18n;

        std::shared_ptr<Layer> _defaultLayerWorld;
        std::shared_ptr<Layer> _defaultLayerDepth;
        std::shared_ptr<Layer> _defaultLayerSkybox;
        std::shared_ptr<Layer> _defaultLayerUi;
        std::shared_ptr<Layer> _defaultLayerImmediate;

        std::vector<std::string> _scriptsOrder;
        std::string _scriptPrefix;

        std::shared_ptr<Lightmapper> _lightmapper;

        std::shared_ptr<BatchManager> _batcher;

        std::shared_ptr<Controller> _controller;
        std::shared_ptr<Keyboard> _keyboard;
        std::shared_ptr<Mouse> _mouse;
        std::shared_ptr<GamePads> _gamepads;
        std::shared_ptr<TouchDevice> _touch;
        std::shared_ptr<ElementInput> _elementInput;
        std::shared_ptr<XrManager> _xr;
        std::shared_ptr<PhysicsWorld> _physicsWorld;

        MakeTickCallback _tick;

        FillMode _fillMode = FillMode::FILLMODE_KEEP_ASPECT;

        ResolutionMode _resolutionMode = ResolutionMode::RESOLUTION_FIXED;

        bool _allowResize = true;

        bool _inFrameUpdate = false;

        double _time = 0.0;

        float _fixedDeltaTime = 1.0f / 60.0f;
        double _fixedTimeAccumulator = 0.0;
        double _updatedTime = 0.0;
        int _maxFixedSubSteps = 8;
        float _fixedTimeAlpha = 0.0f;

        bool _renderNextFrame = false;

        bool _destroyRequested = false;

        std::unordered_map<std::string, std::shared_ptr<Entity>> _entityIndex;

        bool _inTools = false;

        // _tick fills the stats before update/render; a manual update()/render() gets them from render().
        bool _statsFilledThisFrame = false;
        bool _deferUnreadyDraws = true;
        bool _frameRendered = false;
        // For deriving frame time on the manual path.
        double _lastRenderTime = 0.0;

        bool _frameStartCalled = false;
        bool _renderCompositionCalled = false;
        bool _frameEndCalled = false;

        SDL_Window* _window;

        std::unique_ptr<ShaderSourceWatcher> _shaderWatcher;
        bool _shaderWatcherUnavailable = false;
    };

    MakeTickCallback makeTick(const std::shared_ptr<Engine>& engine);
}

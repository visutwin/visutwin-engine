// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.07.2025
//
#include "engine.h"

#include "platform/graphics/runLoopWait.h"
#include <cstdlib>
#include <thread>
#include "framework/components/componentRegistry.h"
#include "framework/components/render/renderComponent.h"
#include "scene/meshInstance.h"

#include <algorithm>
#include <cassert>

#include <SDL3/SDL_video.h>

#include "batching/batchManager.h"
#include "components/componentSystemRegistry.h"
#include "scene/materials/standardMaterial.h"
#include "scene/shader-lib/programLibrary.h"
#include "scene/shader-lib/slangShaders.h"
#include "framework/components/componentSystem.h"
#include "framework/entity.h"
#include "framework/components/script/scriptComponentSystem.h"
#include "framework/assets/asset.h"
#include "scene/frameGraph.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    std::unordered_map<std::string, std::shared_ptr<Engine>> Engine::_engines;

    Engine::Engine(SDL_Window* window) : _window(window)
    {
    }

    MakeTickCallback makeTick(const std::shared_ptr<Engine>& engine) {
        // Weak: the closure lives in Engine::_tick, so a strong capture would be a self-cycle.
        return [weakApp = std::weak_ptr<Engine>(engine)](double timestamp, void* xrFrame) {
            auto app = weakApp.lock();
            if (!app || !app->_graphicsDevice) {
                return;
            }

            if (app->_frameRequestId) {
                app->_frameRequestId = nullptr;
            }

            app->_inFrameUpdate = true;

            double currentTime = app->processTimestamp(timestamp);
            if (currentTime == 0) {
                auto now = std::chrono::high_resolution_clock::now();
                currentTime = std::chrono::duration<double, std::milli>(now.time_since_epoch()).count();
            }

            double ms = currentTime - (app->_time > 0 ? app->_time : currentTime);
            // update() clamps and scales the raw step; the stats record the step actually taken.
            const float rawDt = static_cast<float>(ms / 1000.0);
            const float dt = app->effectiveDeltaTime(rawDt);

            app->_time = currentTime;

            app->_frameRequestId = reinterpret_cast<void*>(1); // Placeholder

            if (app->_graphicsDevice->contextLost()) {
                app->_inFrameUpdate = false;
                return;
            }

            app->fillFrameStatsBasic(currentTime, dt, static_cast<float>(ms));
            app->fillFrameStats();

            app->fire("frameupdate", ms);

            bool skipUpdate = false;

            // An XR session is driven from update() and render() themselves.
            (void)xrFrame;

            if (!skipUpdate) {
                app->update(rawDt);

                app->fire("framerender");

                if (app->_autoRender || app->_renderNextFrame) {
                    app->render();
                    app->_renderNextFrame = false;
                }

                app->fire("frameend");
            }

            app->_inFrameUpdate = false;

            if (app->_destroyRequested) {
                app->destroy();
            }
        };
    }

    Engine::~Engine()
    {
        destroy();
    }

    void Engine::destroy()
    {
        if (_inFrameUpdate) {
            _destroyRequested = true;
            return;
        }

        fire("destroy");

        // A precompile still running ends here, with what was counted so far.
        if (_precompile) {
            finishPrecompile();
        }

        if (_mouse) {
            _mouse->detach();
            _mouse.reset();
        }

        if (_keyboard) {
            _keyboard->detach();
            _keyboard.reset();
        }

        if (_touch) {
            _touch->detach();
            _touch.reset();
        }

        if (_elementInput) {
            _elementInput->detach();
            _elementInput.reset();
        }

        if (_gamepads) {
            _gamepads.reset();
        }

        // The root owns the hierarchy: destroyed after subsystems with borrowed entity pointers have
        // detached, while the component systems still exist for teardown.
        if (_root) {
            _root.reset();
        }

        if (_systems) {
            _systems.reset();
        }

        if (_assets) {
            _assets.reset();
        }

        if (_bundles) {
            _bundles.reset();
        }

        if (_i18n) {
            _i18n.reset();
        }

        if (_loader) {
            _loader->shutdown();
            _loader.reset();
        }

        if (_scene) {
            // Someone else may hold the scene; it must not keep a pointer into this engine.
            _scene->setComponentRegistry(nullptr);
            _scene.reset();
        }

        if (_scripts) {
            _scripts.reset();
        }

        if (_scenes) {
            _scenes.reset();
        }

        if (_lightmapper) {
            _lightmapper.reset();
        }

        if (_batcher) {
            _batcher.reset();
        }

        _entityIndex.clear();

        if (_xr) {
            _xr->end();
            _xr->setEngine(nullptr);
            _xr.reset();
        }

        if (_renderer) {
            _renderer.reset();
        }

        if (_graphicsDevice) {
            // The library holds the device and the static caches hold the library: released here so the
            // device is not kept to process exit (Engine::destroy() in AGENTS.md).
            releaseProgramLibrary(_graphicsDevice.get());
            releaseDefaultMaterial(_graphicsDevice.get());
            _graphicsDevice.reset();
        }

        _tick = nullptr;

        // Remove only this engine: clearing the map would drop every other engine's reference too.
        std::erase_if(_engines, [this](const auto& entry) {
            return entry.second.get() == this;
        });
    }

    void Engine::init(const AppOptions& appOptions)
    {
        _graphicsDevice = appOptions.graphicsDevice;
        if (!_graphicsDevice) {
            throw std::runtime_error("The application cannot be created without a valid GraphicsDevice");
        }

        _components = std::make_unique<ComponentRegistry>();
        _root = std::make_unique<Entity>();
        _root->setEngine(this);
        // The root has no parent, so onInsertChild never sets this.
        _root->setEnabledInHierarchy(true);

        Asset::setDefaultGraphicsDevice(_graphicsDevice);

        initDefaultMaterial();
        initProgramLibrary();

        _stats = std::make_shared<ApplicationStats>(_graphicsDevice);
        _scene = std::make_shared<Scene>(_graphicsDevice);
        _scene->setComponentRegistry(_components.get());

        _loader = std::make_shared<ResourceLoader>(shared_from_this());
        // One query for every KTX2/Basis path, logged because it is hardware dependent.
        const PixelFormat ktx2Target = _graphicsDevice->preferredCompressedRgbaFormat();
        spdlog::info("Engine: KTX2/Basis transcode target for this device: pixel format {}",
            static_cast<uint32_t>(ktx2Target));

        _loader->addHandler(AssetType::TEXTURE,   std::make_unique<TextureResourceHandler>(
            ktx2Target));
        _loader->addHandler(AssetType::CONTAINER,  std::make_unique<ContainerResourceHandler>(
            ktx2Target));
        _loader->addHandler(AssetType::FONT,       std::make_unique<FontResourceHandler>());
        _assets = std::make_shared<AssetRegistry>(_loader);
        _bundles = std::make_shared<BundleRegistry>(_assets);
        _scenes = std::make_shared<SceneRegistry>(shared_from_this());
        _scripts = std::make_shared<ScriptRegistry>(shared_from_this());

        // Before the component systems: RigidBodyComponentSystem reads it in its constructor.
        _physicsWorld = appOptions.physicsWorld;

        _systems = std::make_shared<ComponentSystemRegistry>();
        for (auto componentSystem : appOptions.componentSystems)
        {
            _systems->add(componentSystem(this));
        }

        _i18n = std::make_shared<I18n>(shared_from_this());

        _scriptsOrder = appOptions.scriptsOrder;

        _defaultLayerWorld = std::make_shared<Layer>("World", 1);
        _defaultLayerDepth = std::make_shared<Layer>("Depth", 2);
        _defaultLayerSkybox = std::make_shared<Layer>("Skybox", 3);
        _defaultLayerUi = std::make_shared<Layer>("UI", 4);
        // UI draws in its screens' draw order; distance means nothing for a clip-space element.
        _defaultLayerUi->setTransparentSortMode(SortMode::SORTMODE_MANUAL);
        _defaultLayerImmediate = std::make_shared<Layer>("Immediate", 5);

        auto defaultLayerComposition = std::make_shared<LayerComposition>("default");
        defaultLayerComposition->pushOpaque(_defaultLayerWorld);
        defaultLayerComposition->pushOpaque(_defaultLayerDepth);
        defaultLayerComposition->pushOpaque(_defaultLayerSkybox);
        defaultLayerComposition->pushTransparent(_defaultLayerWorld);
        defaultLayerComposition->pushOpaque(_defaultLayerImmediate);
        defaultLayerComposition->pushTransparent(_defaultLayerImmediate);
        defaultLayerComposition->pushTransparent(_defaultLayerUi);
        _scene->setLayers(defaultLayerComposition);

        _renderer = std::make_shared<ForwardRenderer>(_graphicsDevice, _scene);

        if (appOptions.lightmapper) {
            _lightmapper = appOptions.lightmapper;
        }

        if (appOptions.batchManager) {
            _batcher = appOptions.batchManager;
        } else {
            _batcher = std::make_shared<BatchManager>(_graphicsDevice.get());
        }

        _keyboard = appOptions.keyboard;
        _mouse = appOptions.mouse;
        _touch = appOptions.touch;
        if (_touch) {
            // Touch positions need the canvas size in points (refreshed on resize).
            const auto [width, height] = canvasSize();
            _touch->setWindowSize(width, height);
        }
        _gamepads = appOptions.gamepads;
        _elementInput = appOptions.elementInput;
        if (_elementInput) {
            _elementInput->setEngine(shared_from_this());
        }

        _xr = appOptions.xr;
        if (_xr) {
            _xr->setEngine(this);
        }
        _scriptPrefix = appOptions.scriptPrefix;

        _tick = makeTick(shared_from_this());
    }

    void Engine::initDefaultMaterial()
    {
        auto material = std::make_shared<StandardMaterial>();
        material->setName("Default Material");
        setDefaultMaterial(_graphicsDevice, material);
    }

    void Engine::initProgramLibrary()
    {
        auto library = std::make_shared<ProgramLibrary>(_graphicsDevice);
        setProgramLibrary(_graphicsDevice, library);
    }

    void Engine::start()
    {
        _frame = 0;

        // The initialize phase, in two passes: every script initializes before any post-initializes.
        fire("start");
        _systems->fire("initialize");
        if (auto* scriptSystemBase = _systems->getByComponentType<ScriptComponent>()) {
            if (auto* scriptSystem = dynamic_cast<ScriptComponentSystem*>(scriptSystemBase)) {
                scriptSystem->initialize();
            }
        }
        fire("initialize");

        _systems->fire("postInitialize");
        if (auto* scriptSystemBase = _systems->getByComponentType<ScriptComponent>()) {
            if (auto* scriptSystem = dynamic_cast<ScriptComponentSystem*>(scriptSystemBase)) {
                scriptSystem->postInitialize();
            }
        }
        fire("postinitialize");

        tick();
    }

    void Engine::waitForNextFrame()
    {
        // An XR runtime paces the frame, and the poses the update reads are predicted for it.
        if (_xr && _xr->active()) {
            _xr->waitFrame();
        }
        if (_graphicsDevice) {
            _graphicsDevice->waitForNextFrame();
        }
    }

    void Engine::pollShaderSources()
    {
        if (_shaderWatcherUnavailable || !slangShaderWatchEnabled()) {
            return;
        }
        if (!_shaderWatcher) {
            const auto directory = slangShaderSourceDir();
            if (directory.empty()) {
                spdlog::warn("Shader watcher: no engine/shaders/slang source tree found (VISUTWIN_ENGINE_SHADERS?)");
                _shaderWatcherUnavailable = true;
                return;
            }
            _shaderWatcher = std::make_unique<ShaderSourceWatcher>(directory);
            (void)_shaderWatcher->poll();
            spdlog::info("Shader watcher: watching {}", directory.string());
            return;
        }
        if (!_shaderWatcher->poll()) {
            return;
        }
        int reloaded = reloadChangedSlangShaders(_graphicsDevice.get());
        if (const auto library = getProgramLibrary(_graphicsDevice)) {
            reloaded += library->reloadChangedPrograms();
        }
        spdlog::info("Shader watcher: a source changed; {} shader(s) reloaded", reloaded);
    }

    void Engine::render()
    {
        assert(_graphicsDevice && "Engine::render requires a valid graphics device");
        const auto renderStart = std::chrono::high_resolution_clock::now();
        _graphicsDevice->resetDisplayWaitMilliseconds();
        // Zeroed here, so the tick path and the manual update()/render() path each count one render.
        _graphicsDevice->resetDrawCallsPerFrame();
        // The compute counters span the update too and are kept.
        _graphicsDevice->frameCounters() = FrameCounters{.compute = _graphicsDevice->frameCounters().compute};
        _graphicsDevice->_primsPerFrame.fill(0);
        _graphicsDevice->_shaderSwitchesPerFrame = 0;
        _frameStartCalled = false;
        _renderCompositionCalled = false;
        _frameEndCalled = false;

        // Recompile what a changed shader source touched before this frame resolves a shader.
        pollShaderSources();

        // The last chance to move what this frame draws, after every update.
        fire("prerender");

        // UI element visuals follow what this frame's update did to their elements.
        if (_elementInput) {
            _elementInput->syncElements();
        }

        // This frame's immediate lines, drawn by whatever ran up to here.
        if (Immediate* immediate = _scene ? _scene->immediate() : nullptr) {
            immediate->prepareFrame(_scene->layers().get());
        }

        // A precompile builds the frame's pipelines and renders nothing until they are built.
        if (_precompile && precompileFrame()) {
            if (Immediate* immediate = _scene ? _scene->immediate() : nullptr) {
                immediate->clear();
            }
            return;
        }

        // The XR session's images for this frame, and its camera's views into them.
        if (_xr && _xr->active()) {
            _xr->beginRender();
        }

        // The first frame draws everything, whatever it waits for; after it nothing new stalls one.
        _graphicsDevice->setDeferUnreadyDraws(_deferUnreadyDraws && _frameRendered);
        _graphicsDevice->frameStart();
        _frameStartCalled = true;
        renderComposition();
        _renderCompositionCalled = true;

        // Apps driving update()/render() themselves never reach the tick's fill. After
        // renderComposition (which populates the counters), before "postrender" (the HUD reads them).
        if (!_statsFilledThisFrame && _stats) {
            const double now = static_cast<double>(SDL_GetTicks());
            const double elapsed = _lastRenderTime > 0.0 ? now - _lastRenderTime : 0.0;
            _lastRenderTime = now;
            fillFrameStatsBasic(now, static_cast<float>(elapsed / 1000.0),
                static_cast<float>(elapsed));
            fillFrameStats();
        }

        fire("postrender");

        // Immediate lines last one frame.
        if (Immediate* immediate = _scene ? _scene->immediate() : nullptr) {
            immediate->clear();
        }

        if (_graphicsDevice->insideRenderPass()) {
            spdlog::error("Frame parity violation: render() reached frameEnd while still inside a render pass");
            assert(!_graphicsDevice->insideRenderPass() && "Unbalanced render pass before frameEnd");
        }

        // The XR runtime's images back as it expects them, while the frame still records.
        if (_xr && _xr->active()) {
            _xr->finishRender();
        }

        _graphicsDevice->frameEnd();
        _frameEndCalled = true;
        _frameRendered = true;

        // The frame's GPU work is submitted: the XR runtime may have its images back.
        if (_xr && _xr->active()) {
            _xr->endRender();
        }

        // Render CPU time: wall time less the display wait. Written after "postrender", so the HUD
        // shows the previous frame's figure.
        if (_stats) {
            const double wallMs = std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - renderStart).count();
            _stats->frame().renderTime =
                std::max(0.0, wallMs - _graphicsDevice->displayWaitMilliseconds());
        }

        // Next frame fills its own stats, whichever path drives it.
        _statsFilledThisFrame = false;

        if (!(_frameStartCalled && _renderCompositionCalled && _frameEndCalled)) {
            spdlog::error("Frame parity violation: expected frameStart -> render passes -> frameEnd sequence");
            assert(false && "Invalid frame lifecycle ordering");
        }
    }

    void Engine::tick()
    {
        if (_tick) {
            auto now = std::chrono::high_resolution_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(now.time_since_epoch()).count();
            _tick(ms, nullptr);
        }
    }

    void Engine::precompile(const PrecompileOptions& options, std::function<void(const PrecompileStats&)> onDone)
    {
        if (!_precompile) {
            _precompile = std::make_unique<PrecompileState>();
            _precompile->options = options;
            _precompile->startTime = std::chrono::steady_clock::now();
        }
        if (onDone) {
            _precompile->callbacks.push_back(std::move(onDone));
        }
    }

    int Engine::requestScenePrograms()
    {
        const auto library = _graphicsDevice ? getProgramLibrary(_graphicsDevice) : nullptr;
        if (!library || !_scene) {
            return 0;
        }
        // VISUTWIN_PRECOMPILE_PROGRAMS=0 leaves the programs to the frame-graph phase (A/B control).
        static const bool programsOff = [] {
            const char* value = std::getenv("VISUTWIN_PRECOMPILE_PROGRAMS");
            return value && value[0] == '0';
        }();
        if (programsOff) {
            return 0;
        }
        int started = 0;
        const auto request = [&](const MeshInstance* meshInstance) {
            if (meshInstance && meshInstance->material()) {
                started += library->requestSlangPrograms(meshInstance->material(), meshInstance->castShadows());
            }
        };
        // Every mesh instance a camera could draw: the render components' and the layers' own.
        for (const auto* render : instancesOf<RenderComponent>(&components())) {
            if (render && render->active()) {
                for (const MeshInstance* meshInstance : render->meshInstances()) {
                    request(meshInstance);
                }
            }
        }
        if (const auto& composition = _scene->layers()) {
            for (const auto& layer : composition->layerList()) {
                if (layer) {
                    for (const MeshInstance* meshInstance : layer->meshInstances()) {
                        request(meshInstance);
                    }
                }
            }
        }
        return started;
    }

    bool Engine::precompileFrame()
    {
        PrecompileState& state = *_precompile;
        GraphicsDevice& device = *_graphicsDevice;
        const auto library = getProgramLibrary(_graphicsDevice);

        if (!state.started) {
            // First phase: the Slang programs the scene compiles from source, on compile threads.
            state.started = true;
            state.stats.programs = requestScenePrograms();
            fire("precompile:start");
        }

        const int programsPending = library ? library->pendingSlangPrograms() : 0;
        if (!state.sceneStarted) {
            // The frame graph while the programs compile: a variant of a program still compiling is
            // skipped, and a second pass requests it once the programs are built.
            state.sceneStarted = true;
            {
                // Reset when a "precull" handler throws too, or later frames would keep skipping.
                struct SkipScope
                {
                    ProgramLibrary* library;
                    ~SkipScope()
                    {
                        if (library) {
                            library->setSkipCompilingPrograms(false);
                        }
                    }
                };
                const SkipScope skipScope{library.get()};
                if (library) {
                    library->setSkipCompilingPrograms(programsPending > 0);
                }
                precompileScenePass(state);
            }
            state.sceneRetry = library && library->skippedVariants() > 0;
        } else if (state.sceneRetry && programsPending == 0) {
            state.sceneRetry = false;
            precompileScenePass(state);
        }

        // Kept from going back as pipelines join the total.
        const int pending = (library ? library->pendingSlangPrograms() : 0) + device.precompilePendingCount();
        const int requested = state.stats.programs + state.stats.pipelines;
        state.total = std::max({state.total, requested, pending});
        const int done = state.total - pending;
        const float progress = std::max(state.progress,
            state.total > 0 ? static_cast<float>(done) / static_cast<float>(state.total) : (state.sceneRetry ? 0.0f : 1.0f));
        if (done != state.done || progress != state.progress) {
            state.done = done;
            state.progress = progress;
            fire("precompile:progress", progress);
        }
        if (!state.sceneRetry && pending == 0) {
            finishPrecompile();
            return false;   // this frame renders, with everything built
        }

        // Give the compile threads time without spinning, servicing the main run loop (runLoopWait.h).
        waitServicingRunLoop([] { std::this_thread::sleep_for(std::chrono::milliseconds(4)); });
        return true;
    }

    void Engine::precompileScenePass(PrecompileState& state)
    {
        GraphicsDevice& device = *_graphicsDevice;
        const int shadersBefore = device.liveResourceCounts().shaders;
        const int pipelinesBefore = device.precompilePipelineRequests();
        const auto frameStart = std::chrono::steady_clock::now();
        precompileScene(state.options);
        state.stats.shaders += device.liveResourceCounts().shaders - shadersBefore;
        state.stats.pipelines += device.precompilePipelineRequests() - pipelinesBefore;
        state.stats.frameTime += std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - frameStart).count();
    }

    void Engine::precompileScene(const PrecompileOptions& options)
    {
        if (!_renderer || !_scene || !_graphicsDevice) {
            return;
        }
        const auto& layerComposition = _scene->layers();
        if (!layerComposition) {
            return;
        }
        // Culled for the precompile, passes precompiled instead of rendered; no device frame is begun.
        // Ended when a "precull" handler throws too, or the renderer would stay in this mode.
        struct PrecompileFrameScope
        {
            Renderer& renderer;
            ~PrecompileFrameScope() { renderer.setPrecompileFrame(false); }
        };
        const PrecompileFrameScope frameScope{*_renderer};
        _renderer->setPrecompileFrame(true, options.frustumCulling);
        FrameGraph frameGraph;
        _renderer->buildFrameGraph(&frameGraph, layerComposition.get());
        frameGraph.precompile();
    }

    void Engine::finishPrecompile()
    {
        std::unique_ptr<PrecompileState> state = std::move(_precompile);
        state->stats.time = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - state->startTime).count();
        spdlog::info("Precompile: {} Slang programs, {} shaders and {} render pipelines in {:.0f} ms (building the "
            "frame graph {:.1f} ms)", state->stats.programs, state->stats.shaders, state->stats.pipelines,
            state->stats.time, state->stats.frameTime);
        const auto notify = [&state] {
            for (const auto& callback : state->callbacks) {
                callback(state->stats);
            }
        };
        try {
            fire("precompile:end", state->stats);
        } catch (...) {
            notify();   // a handler that throws must not leave a caller waiting
            throw;
        }
        notify();
    }

    void Engine::renderComposition()
    {
        if (!_frameStartCalled || _frameEndCalled) {
            spdlog::error("Frame parity violation: renderComposition called outside active frame scope");
            assert(false && "renderComposition must run after frameStart and before frameEnd");
        }

        if (!_renderer || !_scene || !_graphicsDevice) {
            return;
        }

        const auto& layerComposition = _scene->layers();
        if (!layerComposition) {
            return;
        }

        FrameGraph frameGraph;
        _renderer->buildFrameGraph(&frameGraph, layerComposition.get());
        frameGraph.render(_graphicsDevice.get());
    }

    std::pair<int, int> Engine::canvasSize() const
    {
        if (_window) {
            int w = 0;
            int h = 0;
            if (SDL_GetWindowSize(_window, &w, &h) && w > 0 && h > 0) {
                return {w, h};
            }
        }
        return _graphicsDevice ? _graphicsDevice->size() : std::pair<int, int>{0, 0};
    }

    void Engine::fillFrameStatsBasic(double now, float dt, float ms)
    {
        _statsFilledThisFrame = true;
        if (_stats) {
            auto& stats = _stats->frame();
            stats.dt = dt;
            stats.ms = ms;
            if (now > stats.timeToCountFrames) {
                stats.fps = stats.fpsAccum;
                stats.fpsAccum = 0;
                stats.timeToCountFrames = now + 1000;
            } else {
                stats.fpsAccum++;
            }

            _stats->drawCalls().total = _graphicsDevice->drawCallsPerFrame();

            stats.gsplats = _graphicsDevice->frameCounters().gsplats;
        }
    }

    void Engine::setCanvasFillMode(FillMode mode, int width, int height)
    {
        _fillMode = mode;
        resizeCanvas(width, height);
    }

    std::pair<int, int> Engine::resizeCanvas(int width, int height)
    {
        if (!_allowResize) {
            return {0, 0};
        }


        auto windowSize = _graphicsDevice->size();   // Would get from an actual window

        if (_fillMode == FillMode::FILLMODE_KEEP_ASPECT && windowSize.second > 0) {
            // The aspect kept is the requested size's, or the window's when none is given.
            const bool requested = width > 0 && height > 0;
            const float r = requested ? static_cast<float>(width) / height
                                      : static_cast<float>(windowSize.first) / windowSize.second;
            const float winR = static_cast<float>(windowSize.first) / windowSize.second;

            if (r > winR) {
                width = windowSize.first;
                height = static_cast<int>(width / r);
            } else {
                height = windowSize.second;
                width = static_cast<int>(height * r);
            }
        } else if (_fillMode == FillMode::FILLMODE_FILL_WINDOW) {
            width = windowSize.first;
            height = windowSize.second;
        }

        updateCanvasSize();

        return {width, height};
    }

    void Engine::setCanvasResolution(ResolutionMode mode, int width, int height)
    {
        _resolutionMode = mode;

        // AUTO: the canvas's resolution unless specified; resizeCanvas takes points.
        if (mode == ResolutionMode::RESOLUTION_AUTO && (width == 0)) {
            const auto points = _graphicsDevice->windowSizeInPoints();
            if (points.first <= 0 || points.second <= 0) {
                return;   // no window: the device keeps the size it was made with
            }
            width = points.first;
            height = points.second;
        }

        _graphicsDevice->resizeCanvas(width, height);
    }

    void Engine::fillFrameStats()
    {
        auto& stats = _stats->frame();

        // What the last render() counted (frameCounters.h; render() zeroes them).
        FrameCounters& counters = _graphicsDevice->frameCounters();
        stats.cameras = counters.camerasRendered;
        stats.cullSetsReused = counters.cullSetsReused;
        stats.deferredDraws = counters.deferredDraws;
        stats.uniformRing = _graphicsDevice->uniformRingStats();
        stats.transformRing = _graphicsDevice->transformRingStats();
        stats.materials = counters.materialSwitches;
        stats.shaders = _graphicsDevice->_shaderSwitchesPerFrame;
        stats.shadowMapUpdates = counters.shadowMapUpdates;
        stats.shadowMapTime = counters.shadowMapTime;
        stats.depthMapTime = 0.0;   // deprecated, never measured
        stats.forwardTime = counters.forwardTime;
        stats.cullTime = counters.cullTime;
        stats.sortTime = counters.sortTime;
        stats.skinTime = counters.skinTime;
        stats.morphTime = counters.morphTime;
        stats.lightClusters = counters.lightClusters;
        stats.lightClustersTime = counters.lightClustersTime;
        stats.computeDispatches = counters.compute.dispatches;
        stats.computePasses = counters.compute.passes;

        auto& prims = _graphicsDevice->_primsPerFrame;
        stats.triangles = prims[PRIMITIVE_TRIANGLES] / 3 +
            std::max(prims[PRIMITIVE_TRISTRIP] - 2, 0) +
            std::max(prims[PRIMITIVE_TRIFAN] - 2, 0);
        stats.otherPrimitives = 0;
        for (int i = 0; i < PRIMITIVE_TRIANGLES; i++) {
            stats.otherPrimitives += prims[i];
        }

        auto& drawCallstats = _stats->drawCalls();
        drawCallstats.forward = counters.forwardDrawCalls;
        drawCallstats.depth = 0;
        drawCallstats.shadow = counters.shadowDrawCalls;
        drawCallstats.skinned = counters.skinDrawCalls;
        drawCallstats.immediate = 0;
        drawCallstats.instanced = 0;
        drawCallstats.removedByInstancing = 0;
        drawCallstats.misc = drawCallstats.total - (drawCallstats.forward + drawCallstats.shadow);

        _stats->misc().renderTargetCreationTime = _graphicsDevice->_renderTargetCreationTime;

        auto& particleStats = _stats->particles();
        particleStats.updatesPerFrame = particleStats._updatesPerFrame;
        particleStats.frameTime = particleStats._frameTime;
        particleStats._updatesPerFrame = 0;
        particleStats._frameTime = 0;
    }

    void Engine::handleInputEvent(const SDL_Event& event)
    {
        if (_touch && (event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)) {
            // In points, whichever event arrives: a density change resizes the drawable, not the window.
            const auto [width, height] = canvasSize();
            _touch->setWindowSize(width, height);
        }
        // UI elements first: a press an element handler stops is withheld from the mouse and touch
        // devices. Keys and gamepads always get everything.
        const bool stopped = _elementInput && _elementInput->handleEvent(event);
        if (_keyboard) {
            _keyboard->handleEvent(event);
        }
        if (_mouse && !stopped) {
            _mouse->handleEvent(event);
        }
        if (_touch && !stopped) {
            _touch->handleEvent(event);
        }
        if (_gamepads) {
            _gamepads->handleEvent(event);
        }
    }

    bool Engine::pointerOverUi() const
    {
        return _elementInput && (_elementInput->hoveredElement() || _elementInput->pressedElement());
    }

    void Engine::inputUpdate(float /*dt*/)
    {
        if (_controller) {
            _controller->update();
        }
        if (_mouse) {
            _mouse->update();
        }
        if (_keyboard) {
            _keyboard->update();
        }
        if (_gamepads) {
            _gamepads->update();
        }
    }

    float Engine::effectiveDeltaTime(const float rawDt) const
    {
        // Clamp, then scale: a stalled frame at half speed advances by half the clamp.
        return std::max(std::min(rawDt, _maxDeltaTime), 0.0f) * _timeScale;
    }

    void Engine::update(float dt)
    {
        dt = effectiveDeltaTime(dt);
        _frame++;
        _updatedTime += dt;

        if (_stats) {
            _stats->frame().fixedUpdateTime = 0.0;
            // Accumulated by RigidBodyComponentSystem::step over the substeps.
            _stats->frame().physicsTime = 0.0;
        }

        // The particle systems dispatch during the update, so compute counting starts here.
        _graphicsDevice->frameCounters().compute = {};

        _graphicsDevice->update();

        // The XR views, camera pose and input, before anything in this update reads them.
        if (_xr && _xr->active()) {
            _xr->update(dt);
        }

        // Camera frames and their effects exist before this update reads them.
        if (_renderer && _scene && _scene->layers()) {
            _renderer->createMissingCameraFrames(*_scene->layers());
        }

        // One completed load callback per frame, so a heavy one does not stall the event loop.
        if (_loader) {
            _loader->processCompletions(1);
        }

        auto updateStart = std::chrono::high_resolution_clock::now();
        bool hasScriptSystem = false;
        bool scriptUpdateCalled = false;
        bool scriptPostUpdateCalled = false;

        _systems->fire(_inTools ? "toolsUpdate" : "update", dt);

        // Scripts update before animation, so what they set is what this frame evaluates;
        // postUpdate scripts see the animated pose.
        if (auto* scriptSystemBase = _systems->getByComponentType<ScriptComponent>()) {
            if (auto* scriptSystem = dynamic_cast<ScriptComponentSystem*>(scriptSystemBase)) {
                hasScriptSystem = true;
                scriptSystem->update(dt);
                scriptUpdateCalled = true;
            }
        }

        _systems->fire("animationUpdate", dt);
        _systems->fire("postUpdate", dt);

        if (auto* scriptSystemBase = _systems->getByComponentType<ScriptComponent>()) {
            if (auto* scriptSystem = dynamic_cast<ScriptComponentSystem*>(scriptSystemBase)) {
                hasScriptSystem = true;
                if (!scriptUpdateCalled) {
                    spdlog::error("Script lifecycle parity violation: postUpdateScripts called before updateScripts");
                    assert(scriptUpdateCalled && "Script postUpdate invoked before script update");
                }
                scriptSystem->postUpdate(dt);
                scriptPostUpdateCalled = true;
            }
        }

        if (hasScriptSystem && !(scriptUpdateCalled && scriptPostUpdateCalled)) {
            spdlog::error("Script lifecycle parity violation: expected script update + postUpdate each frame");
            assert(false && "Incomplete script lifecycle in frame update");
        }

        // Dynamic batch palettes and bounds, after scripts and animation moved the nodes.
        if (_batcher) {
            _batcher->updateAll();
        }

        fire("update", dt);

        _fixedTimeAccumulator += dt;
        int substeps = 0;
        while (_fixedTimeAccumulator >= _fixedDeltaTime
               && substeps < _maxFixedSubSteps) {
            fixedUpdate(_fixedDeltaTime);
            _fixedTimeAccumulator -= _fixedDeltaTime;
            substeps++;
        }
        // Clamp the accumulator if the substep cap was hit.
        if (_fixedTimeAccumulator > _fixedDeltaTime) {
            _fixedTimeAccumulator = _fixedDeltaTime;
        }
        _fixedTimeAlpha = _fixedDeltaTime > 0.0f
            ? static_cast<float>(_fixedTimeAccumulator / _fixedDeltaTime)
            : 0.0f;

        inputUpdate(dt);

        auto updateEnd = std::chrono::high_resolution_clock::now();
        auto updateTime = std::chrono::duration<float, std::milli>(updateEnd - updateStart).count();

        if (_stats) {
            _stats->frame().updateTime = updateTime;
        }
    }

    void Engine::fixedUpdate(float fixedDt)
    {
        auto fixedStart = std::chrono::high_resolution_clock::now();

        _systems->fire("fixedUpdate", fixedDt);

        if (auto* scriptSystemBase = _systems->getByComponentType<ScriptComponent>()) {
            if (auto* scriptSystem = dynamic_cast<ScriptComponentSystem*>(scriptSystemBase)) {
                scriptSystem->fixedUpdate(fixedDt);
            }
        }

        fire("fixedUpdate", fixedDt);

        auto fixedEnd = std::chrono::high_resolution_clock::now();
        if (_stats) {
            _stats->frame().fixedUpdateTime +=
                std::chrono::duration<double, std::milli>(fixedEnd - fixedStart).count();
        }
    }

    void Engine::updateCanvasSize()
    {
        if (!_allowResize) {
            return;
        }

        if (_resolutionMode == ResolutionMode::RESOLUTION_AUTO) {
            // resizeCanvas takes points and applies the device's pixel ratio (maxPixelRatio).
            const auto [w, h] = _graphicsDevice->windowSizeInPoints();
            if (w > 0 && h > 0) {
                _graphicsDevice->resizeCanvas(w, h);
            }
        }
    }

    Entity* Engine::entityById(const EntityId id) const
    {
        Entity* entity = Entity::findById(id);
        return entity && entity->findEngine() == this ? entity : nullptr;
    }

    Entity* Engine::entityByPath(const std::string_view path) const
    {
        Entity* current = _root.get();
        size_t start = 0;
        while (current && start < path.size()) {
            const size_t end = std::min(path.find('/', start), path.size());
            const std::string_view segment = path.substr(start, end - start);
            Entity* next = nullptr;
            current->forEachChild([&](GraphNode* child) {
                if (!next && child->name() == segment) {
                    next = dynamic_cast<Entity*>(child);
                }
            });
            current = next;
            start = end + 1;
        }
        return current && !current->destroying() ? current : nullptr;
    }
}

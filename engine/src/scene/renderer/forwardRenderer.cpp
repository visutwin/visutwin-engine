// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#include <spdlog/spdlog.h>

#include "forwardRenderer.h"

#include "framework/components/componentRegistry.h"

#include <algorithm>
#include <vector>
#include <unordered_set>

#include "framework/components/light/lightComponent.h"
#include "scene/graphics/hillaireAtmosphere.h"
#include "scene/graphics/renderPassCameraFrame.h"
#include "scene/light.h"
#include "renderPassForward.h"
#include "renderPassOcclusionLateDraw.h"
#include "scene/graphics/renderPassOcclusionCull.h"
#include "scene/constants.h"
#include "scene/skinInstance.h"

namespace visutwin::canvas
{
    namespace
    {
        /// Every camera the composition renders, once each, in order of first use.
        std::vector<Camera*> uniqueCameras(const std::vector<RenderAction*>& actions)
        {
            std::vector<Camera*> cameras;
            std::unordered_set<Camera*> seen;
            for (const auto* action : actions) {
                if (action && action->camera) {
                    if (Camera* cam = action->camera->camera(); cam && seen.insert(cam).second) {
                        cameras.push_back(cam);
                    }
                }
            }
            return cameras;
        }

        // The designated camera fits every directional shadow; one-shot and static shadows have
        // only its fit. A lightmap bake's camera wins for its frame (so the bake gets real
        // shadows), otherwise the last camera rendering to the back buffer, else the last seen.
        Camera* selectShadowFitCamera(const std::vector<RenderAction*>& actions)
        {
            Camera* presentationCamera = nullptr;
            Camera* lastCamera = nullptr;
            Camera* lightmapBakeCamera = nullptr;
            for (const auto* action : actions) {
                if (action && action->camera) {
                    if (Camera* cam = action->camera->camera()) {
                        lastCamera = cam;
                        if (cam->lightmapBakePass()) {
                            lightmapBakeCamera = cam;
                        }
                        if (!cam->renderTarget()) {
                            presentationCamera = cam;
                        }
                    }
                }
            }
            if (lightmapBakeCamera) {
                return lightmapBakeCamera;
            }
            return presentationCamera ? presentationCamera : lastCamera;
        }

        bool isDepthLayerAction(const RenderAction& action)
        {
            return action.layer->id() == LAYERID_DEPTH;
        }

        // A camera frame does its own grabs from its offscreen target; any other camera that
        // asked for a grab gets standalone grab passes at its depth layer.
        bool usesStandaloneGrabs(const RenderAction& action)
        {
            const bool cameraOwnsGrabs = action.camera && action.camera->onPostprocessing();
            return !cameraOwnsGrabs &&
                (action.camera->renderSceneColorMap() || action.camera->renderSceneDepthMap());
        }

        bool rendersThroughCameraFrame(const RenderAction& action)
        {
            return action.triggerPostprocess && action.camera && action.camera->onPostprocessing();
        }
    }

    void ForwardRenderer::buildFrameGraph(FrameGraph* frameGraph, LayerComposition* layerComposition)
    {
        frameGraph->reset();
        syncShadowComponentRegistry();

        // GPU skinning: palettes recompute lazily at first use and are shared for the frame.
        SkinInstance::beginFrame();

        createMissingCameraFrames(*layerComposition);

        // Culling happens at build time; every shadow and cookie pass below is built from it.
        cullMeshInstancesForFrame(*layerComposition);
        cullLightsForFrame(*layerComposition);

        for (const auto& prependPass : _prependPasses) {
            if (prependPass) {
                frameGraph->addRenderPass(prependPass);
            }
        }

        addAtmospherePasses(frameGraph, *layerComposition);

        const std::vector<Light*> atlasLights = addLocalShadowPasses(frameGraph);
        if (_scene->clusteredLightingEnabled()) {
            addClusteredLightingPass(frameGraph, atlasLights);
        }

        // Drop the frame's grid assignments; the pooled grids survive.
        resetClusters();

        cullDirectionalShadowsAndInstances(*layerComposition);

        addRenderActionPasses(frameGraph, layerComposition);

        for (const auto& appendPass : _appendPasses) {
            if (appendPass) {
                frameGraph->addRenderPass(appendPass);
            }
        }

        // Only now that every shadow pass is added: retiring a one-shot request earlier would
        // make the predicate impure and lose a culled light's shadow.
        consumeOneShotShadows();
    }

    void ForwardRenderer::syncOitDepthRequests(LayerComposition& layerComposition)
    {
        std::vector<std::pair<CameraComponent*, bool>> cameras;
        for (const auto* action : layerComposition.renderActions()) {
            if (!action || !action->camera) {
                continue;
            }
            const bool oit = isOrderIndependentAction(*action);
            const auto found = std::find_if(cameras.begin(), cameras.end(),
                [action](const auto& entry) { return entry.first == action->camera; });
            if (found == cameras.end()) {
                cameras.emplace_back(action->camera, oit);
            } else {
                found->second = found->second || oit;
            }
        }
        for (const auto& [camera, oit] : cameras) {
            camera->setOitDepthRequest(oit);
        }
    }

    std::shared_ptr<RenderPassOit> ForwardRenderer::oitPassFor(CameraComponent* camera, const Layer* layer)
    {
        const uint64_t frame = _device->renderVersion();
        std::erase_if(_oitPasses, [frame](const auto& entry) { return entry.second.frame + 1 < frame; });
        auto& entry = _oitPasses[{camera, layer}];
        if (!entry.pass) {
            entry.pass = std::make_shared<RenderPassOit>(_device, nullptr, _scene.get(), this, camera);
        }
        entry.frame = frame;
        return entry.pass;
    }

    void ForwardRenderer::createMissingCameraFrames(LayerComposition& layerComposition)
    {
        // A camera drawing an order-independent transparency layer needs its scene depth map,
        // and a camera frame reads that request when it is built.
        syncOitDepthRequests(layerComposition);

        // Built before the cull so the first frame gets what its effects add to the scene (the
        // dynamic sky's mesh and atlas). The graph build hands the frame its actual block.
        const auto& actions = layerComposition.renderActions();
        for (size_t end = 0; end < actions.size(); ++end) {
            RenderAction* action = actions[end];
            if (!action || !rendersThroughCameraFrame(*action) || action->camera->cameraFrame()) {
                continue;
            }
            size_t start = end;
            while (start > 0 && actions[start - 1] && actions[start - 1]->camera == action->camera) {
                --start;
            }
            const std::vector<RenderAction*> blockActions(actions.begin() + static_cast<std::ptrdiff_t>(start),
                actions.begin() + static_cast<std::ptrdiff_t>(end) + 1);
            action->camera->setCameraFrame(std::make_shared<RenderPassCameraFrame>(
                _device, &layerComposition, _scene.get(), this, blockActions, action->camera, action->renderTarget));
            for (const auto& effect : action->camera->allFrameEffects()) {
                if (effect && effect->active()) {
                    effect->update();
                }
            }
        }
    }

    void ForwardRenderer::cullMeshInstancesForFrame(LayerComposition& layerComposition)
    {
        // Mesh-instance culling, once per (camera, layer), into a cache both sublayers read;
        // batched so precull / postcull fire once per camera.
        const auto& actions = layerComposition.renderActions();

        // ASPECT_AUTO before the cull and the shadow fit read the projection.
        for (Camera* cam : uniqueCameras(actions)) {
            resolveAutoAspectRatio(cam);
        }

        // Per frame, before the cull: the scene's sky is drawn unless an active effect draws
        // one, and the camera jitters as much as its most demanding effect needs.
        for (Camera* cam : uniqueCameras(actions)) {
            cam->setSkyVisible(true);
        }
        std::vector<CameraComponent*> throughFrame;
        for (const auto* action : actions) {
            if (action && action->camera && action->camera->camera() && rendersThroughCameraFrame(*action)) {
                throughFrame.push_back(action->camera);
                if (action->camera->frameEffectRendersSky()) {
                    action->camera->camera()->setSkyVisible(false);
                }
            }
        }
        for (const auto* action : actions) {
            if (action && action->camera) {
                action->camera->applyFrameEffectJitter(
                    std::find(throughFrame.begin(), throughFrame.end(), action->camera) != throughFrame.end());
            }
        }

        resetCulledInstances();
        for (const auto* action : actions) {
            if (action && action->camera && action->layer) {
                if (Camera* cam = action->camera->camera()) {
                    requestMeshInstanceCull(cam, action->layer);
                }
            }
        }
        executeMeshInstanceCull();
    }

    void ForwardRenderer::addAtmospherePasses(FrameGraph* frameGraph, LayerComposition& layerComposition)
    {
        if (!_scene || !_scene->atmosphereEnabled() || _scene->atmosphereModel() != AtmosphereModel::Hillaire) {
            return;
        }
        if (!_hillaireAtmosphere) {
            _hillaireAtmosphere = std::make_shared<HillaireAtmosphere>(_device);
        }
        std::vector<Camera*> cameras;
        if (_scene->hillaireAtmosphere().aerialPerspective) {
            for (const auto* action : layerComposition.renderActions()) {
                if (action && action->firstCameraUse && action->camera && action->camera->camera()) {
                    cameras.push_back(action->camera->camera());
                }
            }
        }
        _hillaireAtmosphere->addPasses(*frameGraph, *_scene, cameras, precompileFrame());
    }

    void ForwardRenderer::cullLightsForFrame(LayerComposition& layerComposition)
    {
        // Light visibility before anything is built from it. Not in the per-camera shadow loop
        // below, which runs after the local shadow passes are built (a frame-late cull).
        // The flag is a union over cameras, so the reset is outside the loop.
        resetLightVisibility();
        for (Camera* cam : uniqueCameras(layerComposition.renderActions())) {
            cullLights(cam);
        }
    }

    std::vector<Light*> ForwardRenderer::addLocalShadowPasses(FrameGraph* frameGraph)
    {
        _atlasSlotLights.clear();
        // Local-light shadows. Clustered: every shadowed spot and omni renders into the shared
        // LightTextureAtlas (no slot left, no shadow). Non-clustered: each owns its own map.
        const bool clusteredMode = _scene->clusteredLightingEnabled();
        std::vector<Light*> atlasLights;         // clustered: shadow-casting spots and omnis
        std::vector<Light*> localShadowLights;   // non-clustered: own maps, per-face passes
        for (auto* lightComponent : instancesOf<LightComponent>(componentRegistry())) {
            // active(), not enabled(): a light on a disabled entity casts no shadow.
            if (!lightComponent || !lightComponent->active() ||
                lightComponent->type() == LightType::LIGHTTYPE_DIRECTIONAL ||
                !lightComponent->castShadows()) {
                continue;
            }
            Light* sceneLight = lightComponent->light();
            if (!sceneLight) {
                continue;
            }
            if (clusteredMode) {
                // Only visible lights take atlas slots: the split follows their count.
                if (sceneLight->visibleThisFrame()) {
                    atlasLights.push_back(sceneLight);
                }
            } else {
                // A light atlased while clustering was on must not keep its slot.
                sceneLight->setAtlasViewportAllocated(false);
                localShadowLights.push_back(sceneLight);
            }
        }

        // Assign atlas slots BEFORE cullLocalLights, which reads them.
        if (clusteredMode && _lightTextureAtlas) {
            // Configured right before it updates (AGENTS.md, shadow atlas resolution). A cookie
            // light needs a slot too, shadowed or not; only the casters are culled below.
            std::vector<Light*>& slotLights = _atlasSlotLights;
            slotLights = atlasLights;
            bool anyCookieLight = false;
            if (_scene && _scene->lighting().cookiesEnabled) {
                for (auto* lightComponent : instancesOf<LightComponent>(componentRegistry())) {
                    if (!lightComponent || !lightComponent->active() || !lightComponent->cookie() ||
                        lightComponent->type() == LightType::LIGHTTYPE_DIRECTIONAL) {
                        continue;
                    }
                    Light* sceneLight = lightComponent->light();
                    if (!sceneLight || !sceneLight->visibleThisFrame()) {
                        continue;
                    }
                    // The cookie's shape has to match the light, as on the main path.
                    const bool omni = lightComponent->type() != LightType::LIGHTTYPE_SPOT;
                    if (omni != lightComponent->cookie()->isCubemap()) {
                        continue;
                    }
                    anyCookieLight = true;
                    if (std::find(slotLights.begin(), slotLights.end(), sceneLight) == slotLights.end()) {
                        slotLights.push_back(sceneLight);
                    }
                }
            }
            if (_scene) {
                const auto& lightingParams = _scene->lighting();
                _lightTextureAtlas->configure(lightingParams.shadowAtlasResolution, lightingParams.atlasSplit,
                    lightingParams.atlasImportanceSizing);
                _lightTextureAtlas->configureCookies(lightingParams.cookieAtlasResolution, anyCookieLight);
            }
            _lightTextureAtlas->update(slotLights);
        }
        const auto& cullList = clusteredMode ? atlasLights : localShadowLights;
        if (!cullList.empty()) {
            _shadowRendererLocal->cullLocalLights(cullList, _device);
        }
        // Per-face passes for lights owning their maps (empty under clustering).
        _shadowRendererLocal->buildNonClusteredRenderPasses(frameGraph, localShadowLights);
        return atlasLights;
    }

    void ForwardRenderer::addClusteredLightingPass(FrameGraph* frameGraph, const std::vector<Light*>& atlasLights)
    {
        const auto lighting = _scene->lighting();
        // One atlas pass renders every atlased light with a pending render; the cookie pass
        // copies the slotted lights' cookies into the cookie atlas.
        _renderPassUpdateClustered->update(frameGraph, lighting.shadowsEnabled, lighting.cookiesEnabled,
            _atlasSlotLights, atlasLights);
        frameGraph->addRenderPass(_renderPassUpdateClustered);
    }

    void ForwardRenderer::cullDirectionalShadowsAndInstances(LayerComposition& layerComposition)
    {
        // Fits the directional shadow cameras into _cameraDirShadowLights, cleared first so a
        // destroyed camera leaves no dangling key.
        _cameraDirShadowLights.clear();

        // The designated camera fits every directional shadow; other cameras fit their own
        // realtime ones, rendered right before they draw.
        const auto& actions = layerComposition.renderActions();
        // The shadows with shadow bounds: one fit for every camera.
        cullBoundedShadowmaps();
        Camera* shadowFitCamera = selectShadowFitCamera(actions);
        // A shadow pass that renders for no view camera of its own (a local light, a bounded
        // directional one) picks its casters' levels of detail as this camera sees them.
        if (ShadowRenderer* shadows = shadowRenderer()) {
            GraphNode* fitNode = shadowFitCamera ? shadowFitCamera->node() : nullptr;
            const Vector3 fitPosition = fitNode ? fitNode->position() : Vector3();
            shadows->setLodViewer(fitNode ? &fitPosition : nullptr);
        }
        const std::vector<Camera*> cameras = uniqueCameras(actions);
        for (Camera* cam : cameras) {
            const CameraComponent* cameraComponent = nullptr;
            for (const auto* action : actions) {
                if (action && action->camera && action->camera->camera() == cam) {
                    cameraComponent = action->camera;
                    break;
                }
            }
            cullShadowmaps(cam, cameraComponent, cam == shadowFitCamera);
        }

        // GPU instance culling for every camera and every shadow face, each into its own output,
        // before any pass.
        dispatchGpuInstanceCulling(cameras);
        dispatchGpuShadowCulling();
        dispatchGSplatSorts(actions);
    }

    void ForwardRenderer::addRenderActionPasses(FrameGraph* frameGraph, LayerComposition* layerComposition)
    {
        // Consecutive render actions form BLOCKS, each rendered by one pass.
        const auto& renderActions = layerComposition->renderActions();
        const int actionCount = static_cast<int>(renderActions.size());
        int startIndex = 0;
        bool newStart = true;
        RenderTarget* renderTarget = nullptr;

        bool boundedShadowsAdded = false;
        for (int i = 0; i < actionCount; i++) {
            auto* renderAction = renderActions[i];
            // A camera's directional shadows render right before its first action; bounded
            // shadows once, before the frame's first camera.
            if (renderAction->firstCameraUse && renderAction->camera) {
                if (!boundedShadowsAdded) {
                    boundedShadowsAdded = true;
                    addDirectionalShadowPasses(frameGraph, nullptr);
                }
                addDirectionalShadowPasses(frameGraph, renderAction->camera->camera());
            }
            if (renderAction->useCameraPasses) {
                // The first and last forward pass among the camera's own passes fire its
                // prerender and postrender.
                const auto& cameraPasses = renderAction->camera->renderPasses();
                RenderPassForward* firstForward = nullptr;
                RenderPassForward* lastForward = nullptr;
                for (const auto& renderPass : cameraPasses) {
                    if (auto* forward = dynamic_cast<RenderPassForward*>(renderPass.get());
                        forward && forward->enabled()) {
                        forward->setCameraUse(false, false);
                        firstForward = firstForward ? firstForward : forward;
                        lastForward = forward;
                    }
                }
                if (firstForward) {
                    firstForward->setCameraUse(true, firstForward == lastForward);
                    if (lastForward != firstForward) {
                        lastForward->setCameraUse(false, true);
                    }
                }
                for (const auto& renderPass : cameraPasses) {
                    if (renderPass) {
                        frameGraph->addRenderPass(renderPass);
                    }
                }
                addCameraAfterPasses(frameGraph, renderAction->camera);
                continue;
            }

            // start of block of render actions rendering to the same render target
            if (newStart) {
                newStart = false;
                startIndex = i;
                renderTarget = renderAction->renderTarget.get();
            }

            const RenderAction* nextRenderAction = i + 1 < actionCount ? renderActions[i + 1] : nullptr;
            if (endsRenderActionBlock(*renderAction, nextRenderAction, renderTarget)) {
                // A multi-view camera renders the block once per view into the view's target;
                // with no views yet it renders nothing.
                Camera* blockCamera = renderAction->camera ? renderAction->camera->camera() : nullptr;
                if (blockCamera && blockCamera->multiView()) {
                    const auto& views = blockCamera->views();
                    _blockViewCount = static_cast<int>(views.size());
                    for (int v = 0; v < _blockViewCount; ++v) {
                        if (!views[v].renderTarget) {
                            continue;
                        }
                        _blockViewIndex = v;
                        _blockViewTarget = views[v].renderTarget;
                        addRenderActionBlock(frameGraph, layerComposition, _blockViewTarget.get(), startIndex, i);
                    }
                    _blockViewIndex = -1;
                    _blockViewCount = 0;
                    _blockViewTarget.reset();
                    if (renderAction->lastCameraUse) {
                        addCameraAfterPasses(frameGraph, renderAction->camera);
                    }
                    newStart = true;
                    continue;
                }
                addRenderActionBlock(frameGraph, layerComposition, renderTarget, startIndex, i);
                // a target over multisampled textures resolves its depth after it is rendered
                if (renderAction->renderTarget && renderAction->renderTarget->depthResolveBuffer()) {
                    addDepthResolvePass(frameGraph, renderAction->renderTarget);
                }
                // a target asking for Gaussian mips gets its chain rendered after it
                if (renderAction->renderTarget && renderAction->renderTarget->colorBufferCount() > 0 &&
                    renderAction->renderTarget->getColorBuffer(0) &&
                    renderAction->renderTarget->getColorBuffer(0)->gaussianMipmaps()) {
                    addGaussianMipmapPass(frameGraph, renderAction->renderTarget);
                }
                // after the camera's last block, its grabs included
                if (renderAction->lastCameraUse) {
                    addCameraAfterPasses(frameGraph, renderAction->camera);
                }
                newStart = true;
            }
        }
    }

    void ForwardRenderer::addDepthResolvePass(FrameGraph* frameGraph, const std::shared_ptr<RenderTarget>& target)
    {
        // The passes of targets that are gone go with them.
        std::erase_if(_depthResolvePasses, [](const auto& pass) { return !pass->source(); });
        std::shared_ptr<RenderPassDepthResolve> resolve;
        for (const auto& pass : _depthResolvePasses) {
            if (pass->source() == target) {
                resolve = pass;
                break;
            }
        }
        if (!resolve) {
            resolve = std::make_shared<RenderPassDepthResolve>(_device, target);
            _depthResolvePasses.push_back(resolve);
        }
        resolve->update();
        frameGraph->addRenderPass(resolve);
    }

    void ForwardRenderer::addGaussianMipmapPass(FrameGraph* frameGraph, const std::shared_ptr<RenderTarget>& target)
    {
        // The passes of targets that are gone go with them.
        std::erase_if(_gaussianMipmapPasses, [](const auto& pass) { return !pass->target(); });
        std::shared_ptr<RenderPassGaussianMipmaps> mipmaps;
        for (const auto& pass : _gaussianMipmapPasses) {
            if (pass->target() == target) {
                mipmaps = pass;
                break;
            }
        }
        if (!mipmaps) {
            mipmaps = std::make_shared<RenderPassGaussianMipmaps>(_device, target);
            _gaussianMipmapPasses.push_back(mipmaps);
        }
        frameGraph->addRenderPass(mipmaps);
    }

    void ForwardRenderer::addCameraAfterPasses(FrameGraph* frameGraph, const CameraComponent* camera)
    {
        if (!camera || !camera->camera()) {
            return;
        }
        // The Hi-Z pyramid first, from the depth the camera rendered, so an after-pass of the
        // application reads this frame's.
        if (const auto& hiZ = camera->camera()->renderPassHiZ()) {
            frameGraph->addRenderPass(hiZ);
        }
        // The graph leaves a disabled pass out.
        for (const auto& pass : camera->afterPasses()) {
            if (pass) {
                frameGraph->addRenderPass(pass);
            }
        }
    }

    void ForwardRenderer::addDirectionalShadowPasses(FrameGraph* frameGraph, Camera* camera)
    {
        auto* directionalShadowRenderer = shadowRendererDirectional();
        const auto entry = _cameraDirShadowLights.find(camera);
        if (!directionalShadowRenderer || entry == _cameraDirShadowLights.end()) {
            return;
        }
        directionalShadowRenderer->buildNonClusteredRenderPasses(frameGraph, {{camera, entry->second}});
    }

    bool ForwardRenderer::endsRenderActionBlock(const RenderAction& action, const RenderAction* next,
        const RenderTarget* blockTarget) const
    {
        // The last action ends its block.
        if (!next) {
            return true;
        }

        // A camera with standalone grabs ends a block at its depth layer so the grab runs
        // between. A camera frame must not be split there: it needs every action of its camera.
        const bool isGrabPass = isDepthLayerAction(action) && usesStandaloneGrabs(action);
        const bool isNextLayerDepth = !next->useCameraPasses && isDepthLayerAction(*next);
        const bool isNextLayerGrabPass = isNextLayerDepth && usesStandaloneGrabs(action);
        if (isGrabPass || isNextLayerGrabPass) {
            return true;
        }

        // A non-grab depth layer is skipped as depth-only and must not break the block (a camera
        // frame would lose the opaque world). A camera change always ends the block: a pass
        // clears only for its first action.
        if (next->camera != action.camera) {
            return true;
        }

        const bool nextIsNonGrabDepth = isNextLayerDepth && !isNextLayerGrabPass;
        if (next->renderTarget.get() != blockTarget && !nextIsNonGrabDepth) {
            return true;
        }

        // A camera's first action needs its directional shadows rendered before it.
        Camera* nextCamera = next->camera ? next->camera->camera() : nullptr;
        return next->firstCameraUse && _cameraDirShadowLights.contains(nextCamera);
    }

    void ForwardRenderer::addRenderActionBlock(FrameGraph* frameGraph, LayerComposition* layerComposition,
        RenderTarget* renderTarget, const int startIndex, const int endIndex)
    {
        RenderAction* lastAction = layerComposition->renderActions()[endIndex];
        const bool isDepthLayer = isDepthLayerAction(*lastAction);
        const bool multiView = _blockViewIndex >= 0;
        // DEVIATION: a multi-view camera gets no camera frame and no scene grabs; both are built
        // around one view and one target.
        if (multiView && !_multiViewLimitsWarned &&
            (rendersThroughCameraFrame(*lastAction) || (isDepthLayer && lastAction->camera &&
                (lastAction->camera->renderSceneColorMap() || lastAction->camera->renderSceneDepthMap())))) {
            _multiViewLimitsWarned = true;
            spdlog::warn("A multi-view (XR) camera renders without post-processing and without the scene "
                "colour and depth maps.");
        }
        const bool useCameraFrame = !multiView && rendersThroughCameraFrame(*lastAction);

        // A block holding nothing but the depth layer renders nothing itself.
        if (const bool isDepthOnly = isDepthLayer && startIndex == endIndex; !isDepthOnly) {
            if (useCameraFrame) {
                addCameraFramePass(frameGraph, layerComposition, startIndex, endIndex);
            } else {
                addMainRenderPass(frameGraph, layerComposition, renderTarget, startIndex, endIndex);
            }
        }

        // depth layer triggers grab passes if enabled
        if (isDepthLayer && !useCameraFrame && !multiView) {
            addGrabPasses(frameGraph, layerComposition, endIndex);
        }
    }

    void ForwardRenderer::addCameraFramePass(FrameGraph* frameGraph, LayerComposition* layerComposition,
        const int startIndex, const int endIndex)
    {
        const auto& renderActions = layerComposition->renderActions();
        std::vector<RenderAction*> blockActions;
        blockActions.reserve(static_cast<size_t>(endIndex - startIndex + 1));
        for (int actionIndex = startIndex; actionIndex <= endIndex; ++actionIndex) {
            if (auto* blockAction = renderActions[actionIndex]) {
                blockActions.push_back(blockAction);
            }
        }
        if (blockActions.empty()) {
            return;
        }

        // The persistent CameraFrame (its targets and TAA history survive frames) composes into
        // the camera's target, or the back buffer (null).
        CameraComponent* cameraComponent = renderActions[endIndex]->camera;
        const std::shared_ptr<RenderTarget>& target = renderActions[endIndex]->renderTarget;
        auto cameraFramePass = cameraComponent->cameraFrame();
        if (!cameraFramePass) {
            cameraFramePass = std::make_shared<RenderPassCameraFrame>(
                _device, layerComposition, _scene.get(), this, blockActions, cameraComponent, target);
            cameraComponent->setCameraFrame(cameraFramePass);
        } else {
            cameraFramePass->updateSourceActions(
                blockActions, layerComposition, _scene.get(), this, target);
        }
        frameGraph->addRenderPass(cameraFramePass);
    }

    void ForwardRenderer::addGrabPasses(FrameGraph* frameGraph, LayerComposition* layerComposition,
        const int depthIndex)
    {
        const RenderAction& depthLayerAction = *layerComposition->renderActions()[depthIndex];
        CameraComponent* cameraComponent = depthLayerAction.camera;
        const auto colorGrabPass = cameraComponent->renderSceneColorMap()
            ? cameraComponent->camera()->renderPassColorGrab() : nullptr;
        const auto depthGrabPass = cameraComponent->renderSceneDepthMap()
            ? cameraComponent->camera()->renderPassDepthGrab() : nullptr;
        if (colorGrabPass) {
            colorGrabPass->setSource(depthLayerAction.renderTarget);
        }
        // A late pass goes between the depth grab, which its pyramid is built from, and the colour
        // grab, which then holds what it drew.
        const std::vector<RenderAction*> lateActions = depthGrabPass
            ? occlusionLateActions(layerComposition, depthIndex) : std::vector<RenderAction*>{};
        if (!lateActions.empty()) {
            frameGraph->addRenderPass(depthGrabPass);
            Camera* camera = cameraComponent->camera();
            frameGraph->addRenderPass(std::make_shared<RenderPassOcclusionCull>(_device, this, camera, true));
            auto draw = std::make_shared<RenderPassOcclusionLateDraw>(_device, layerComposition, _scene.get(), this,
                cameraComponent);
            draw->init(lateActions.front()->renderTarget ? lateActions.front()->renderTarget : camera->renderTarget());
            draw->setActions(lateActions);
            frameGraph->addRenderPass(draw);
            if (colorGrabPass) {
                frameGraph->addRenderPass(colorGrabPass);
            }
            return;
        }
        if (colorGrabPass) {
            frameGraph->addRenderPass(colorGrabPass);
        }
        if (depthGrabPass) {
            frameGraph->addRenderPass(depthGrabPass);
        }
    }

    std::vector<RenderAction*> ForwardRenderer::occlusionLateActions(LayerComposition* layerComposition,
        const int depthIndex) const
    {
        const auto& renderActions = layerComposition->renderActions();
        const RenderAction& depthLayerAction = *renderActions[depthIndex];
        CameraComponent* cameraComponent = depthLayerAction.camera;
        Camera* camera = cameraComponent ? cameraComponent->camera() : nullptr;
        std::vector<RenderAction*> actions;
        if (!camera || !camera->gpuOcclusionSecondPhase() || !camera->renderPassHiZ() ||
            camera->occlusionRejectedVersion() != _device->renderVersion()) {
            return actions;
        }
        // The camera's opaque actions before its depth layer, on the target of the last of them:
        // what it has drawn there so far.
        for (int i = depthIndex - 1; i >= 0; --i) {
            RenderAction* action = renderActions[i];
            if (!action || action->camera != cameraComponent) {
                break;
            }
            if (!action->transparent && !action->useCameraPasses && !isDepthLayerAction(*action) &&
                (actions.empty() || action->renderTarget == actions.front()->renderTarget)) {
                actions.insert(actions.begin(), action);
            }
        }
        return actions;
    }

    void ForwardRenderer::addMainRenderPass(FrameGraph* frameGraph, LayerComposition* layerComposition,
        RenderTarget* renderTarget, int startIndex, int endIndex)
    {
        if (!frameGraph || !layerComposition) {
            return;
        }

        const auto& renderActions = layerComposition->renderActions();
        if (renderActions.empty() || startIndex < 0 || endIndex < startIndex ||
            static_cast<size_t>(endIndex) >= renderActions.size()) {
            return;
        }

        auto* firstRenderAction = renderActions[startIndex];
        if (!firstRenderAction || !firstRenderAction->camera) {
            return;
        }

        std::shared_ptr<RenderTarget> passTarget = firstRenderAction->renderTarget;
        if (_blockViewIndex >= 0) {
            passTarget = _blockViewTarget;
        } else if (!passTarget && renderTarget != nullptr) {
            // Fallback until render actions are the single source of truth.
            passTarget = firstRenderAction->camera->camera() ? firstRenderAction->camera->camera()->renderTarget() : nullptr;
        }

        // A block holds one camera's actions. Keep the composition's firstCameraUse /
        // lastCameraUse; never rewrite them per block (AGENTS.md). An order-independent
        // transparency layer splits the block around its RenderPassOit.
        std::shared_ptr<RenderPassForward> mainPass;
        for (int i = startIndex; i <= endIndex; ++i) {
            auto* ra = renderActions[i];
            if (!ra) {
                continue;
            }
            if (isOrderIndependentAction(*ra)) {
                if (mainPass) {
                    frameGraph->addRenderPass(mainPass);
                    mainPass.reset();
                }
                const auto size = passTarget ? std::pair{passTarget->width(), passTarget->height()} : _device->size();
                auto oitPass = oitPassFor(ra->camera, ra->layer);
                oitPass->setLayerComposition(layerComposition);
                oitPass->setup({ra}, passTarget, size.first, size.second, false, true);
                frameGraph->addRenderPass(oitPass);
                continue;
            }
            if (!mainPass) {
                mainPass = std::make_shared<RenderPassForward>(
                    _device, layerComposition, _scene.get(), this, firstRenderAction->camera
                );
                mainPass->init(passTarget);
                if (_blockViewIndex >= 0) {
                    mainPass->setView(_blockViewIndex, _blockViewIndex == 0,
                        _blockViewIndex == _blockViewCount - 1);
                }
            }
            mainPass->addRenderAction(ra);
        }
        if (mainPass) {
            frameGraph->addRenderPass(mainPass);
        }
    }
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#include "shadowRendererLocal.h"

#include "omniShadowCasterClassification.h"

#include <algorithm>
#include <cmath>

#include "core/scopedTimer.h"
#include "lightCamera.h"
#include "renderPassShadowLocalNonClustered.h"
#include "renderPassVsmBlur.h"
#include "shadowCasterFiltering.h"
#include "scene/frustumUtils.h"
#include "scene/meshInstance.h"
#include "scene/lighting/lightTextureAtlas.h"
#include "platform/graphics/texture.h"
#include "shadowMap.h"
#include "scene/graphNode.h"
#include "platform/graphics/graphicsDevice.h"
#include "spdlog/spdlog.h"
#include "core/math/defines.h"

namespace visutwin::canvas
{
    namespace
    {
        // A spot's face: the casters inside its cone's frustum.
        void cullShadowCastersSpot(Light* light, const std::vector<ShadowCasterBounds>& casters, const int frame)
        {
            LightRenderData* rd = light->getRenderData(nullptr, 0);
            if (!rd || !rd->shadowCamera || !rd->shadowCamera->node()) {
                return;
            }
            Camera* shadowCamera = rd->shadowCamera.get();
            const Frustum frustum = buildCameraFrustum(shadowCamera, shadowCamera->node());

            rd->visibleCasters.clear();
            rd->visibleCastersFrame = frame;
            for (const auto& caster : casters) {
                if (!caster.meshInstance->castsFor(light)) {
                    continue;
                }
                if (caster.cull && !isVisibleInFrustum(frustum, caster.aabb)) {
                    continue;
                }
                rd->visibleCasters.push_back(caster.meshInstance);
            }
        }
    }

    Camera* ShadowRendererLocal::prepareLights(std::vector<Light*>& shadowLights, const std::vector<Light*>& lights) {
        Camera* shadowCamera = nullptr;

        for (auto* light : lights) {
            if (_shadowRenderer->needsShadowRendering(light) && light->atlasViewportAllocated()) {
                shadowLights.push_back(light);

                for (int face = 0; face < light->numShadowFaces(); face++) {
                    shadowCamera = _shadowRenderer->prepareFace(light, nullptr, face);
                }
            }
        }

        return shadowCamera;
    }

    void ShadowRendererLocal::buildNonClusteredRenderPasses(FrameGraph* frameGraph, const std::vector<Light*>& localLights)
    {
        for (size_t i = 0; i < localLights.size(); i++) {
            Light* light = localLights[i];
            const bool needsRendering = _shadowRenderer->needsShadowRendering(light);
            if (needsRendering) {
                // Only spot lights support VSM.
                bool applyVsm = light->type() == LightType::LIGHTTYPE_SPOT;

                // Omni lights render 6 cube faces (separate slices), spots 1.
                const int faceCount = light->numShadowFaces();
                for (int face = 0; face < faceCount; face++) {
                    auto renderPass = std::make_shared<RenderPassShadowLocalNonClustered>(_device, _shadowRenderer, light, face, applyVsm);
                    frameGraph->addRenderPass(renderPass);
                }

                // A VSM spot's moments are blurred as a directional light's are.
                if (applyVsm && light->shadowType() == SHADOW_VSM_16F && light->vsmBlurSize() > 1) {
                    ShadowMap* sm = light->shadowMap();
                    if (sm && sm->blurTempTexture() && sm->blurTempRenderTarget() && !sm->renderTargets().empty()) {
                        const int resolution = light->shadowResolution();
                        const int filterSize = std::max(1, (light->vsmBlurSize() - 1) / 2);
                        frameGraph->addRenderPass(std::make_shared<RenderPassVsmBlur>(_device,
                            sm->shadowTexture(), sm->blurTempRenderTarget(), resolution, true, filterSize, 1.0f,
                            light->vsmBlurMode() == BLUR_BOX));
                        frameGraph->addRenderPass(std::make_shared<RenderPassVsmBlur>(_device,
                            sm->blurTempTexture(), sm->renderTargets()[0], resolution, false, filterSize, 1.0f,
                            light->vsmBlurMode() == BLUR_BOX));
                    }
                }
            }
        }
    }

    void ShadowRendererLocal::cullLocalLights(const std::vector<Light*>& localLights,
        const std::shared_ptr<GraphicsDevice>& device)
    {
        _device = device;

        // Collected on first need, once for every light culled here.
        bool castersCollected = false;
        const int frame = device ? device->renderVersion() : -1;

        for (auto* light : localLights) {
            if (!light || !light->castShadows() || !light->enabled()) {
                continue;
            }

            // The light owns its shadow map.
            if (!light->shadowMap()) {
                light->setShadowMap(ShadowMap::create(device.get(), light));
                if (!light->shadowMap()) {
                    spdlog::warn("[LocalShadow] shadow map allocation FAILED for light");
                }
            }

            if (!light->shadowMap()) {
                continue;
            }

            const bool isOmni = (light->type() == LightType::LIGHTTYPE_OMNI);

            // Omni: 6 faces (LightCamera::create set each face's rotation and fov); spot: 1.
            const int faceCount = light->numShadowFaces();
            for (int face = 0; face < faceCount; ++face) {
                LightRenderData* rd = light->getRenderData(nullptr, face);
                if (!rd || !rd->shadowCamera || !rd->shadowCamera->node()) {
                    continue;
                }

                Camera* shadowCam = rd->shadowCamera.get();
                GraphNode* lightNode = light->node();
                if (!lightNode) {
                    continue;
                }

                shadowCam->node()->setPosition(lightNode->position());

                if (light->type() == LightType::LIGHTTYPE_SPOT) {
                    // Spot: FOV = outerConeAngle * 2, and a local -90 degree X rotation, since
                    // the light emits down -Y and the camera looks down -Z.
                    shadowCam->node()->setRotation(
                        lightNode->rotation() * Quaternion::fromEulerAngles(-90.0f, 0.0f, 0.0f));
                    shadowCam->setFov(std::min(light->outerConeAngle() * 2.0f, 179.0f));
                    shadowCam->setNearClip(light->localShadowNearClip());
                    shadowCam->setFarClip(std::max(light->range(), 0.1f));
                } else {
                    // Omni: 90 degrees, widened by kShadowEdgePixels for an atlas tile so a
                    // filter at the edge stays inside (the shader insets its UV to match).
                    float fov = 90.0f;
                    if (light->atlasViewportAllocated() && light->shadowMap() &&
                        light->shadowMap()->shadowTexture()) {
                        const float atlasSize = static_cast<float>(light->shadowMap()->shadowTexture()->width());
                        const float tileSize = std::max(atlasSize * light->atlasViewport().getZ() / 3.0f, 1.0f);
                        const float filterSize = (2.0f / tileSize) * static_cast<float>(LightTextureAtlas::kShadowEdgePixels);
                        fov = std::atan(1.0f + filterSize) * RAD_TO_DEG * 2.0f;
                    }
                    shadowCam->setFov(fov);
                    shadowCam->setNearClip(light->localShadowNearClip());
                    shadowCam->setFarClip(std::max(light->range(), 0.1f));
                }

                // A light outside the atlas renders into the whole of its own map (one that has
                // just left the atlas must not keep a stale rect).
                if (!light->atlasViewportAllocated()) {
                    rd->shadowViewport = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
                    rd->shadowScissor = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
                }

                int renderTargetIndex = (light->type() == LightType::LIGHTTYPE_DIRECTIONAL) ? 0 : face;
                const auto& rts = light->shadowMap()->renderTargets();
                if (renderTargetIndex < static_cast<int>(rts.size())) {
                    shadowCam->setRenderTarget(rts[renderTargetIndex]);
                }
            }

            // The casters each face draws (omni: six faces classified in one sweep; spot: its
            // frustum), after the cameras above are set, and only for a light whose shadow
            // renders this frame. A pass with no list for its frame collects for itself.
            if (_shadowRenderer->needsShadowRendering(light)) {
                // Counted as culling.
                const ScopedMilliseconds cullTimer(device->frameCounters().cullTime);
                if (!castersCollected) {
                    collectLightIndependentShadowCasters(_casters, _shadowRenderer->componentRegistry());
                    castersCollected = true;
                }
                if (isOmni) {
                    cullShadowCastersOmni(light, _casters, frame);
                } else {
                    cullShadowCastersSpot(light, _casters, frame);
                }
            }

            // The spot shadow VP (omni lookups are by direction and use none).
            if (!isOmni) {
                LightRenderData* rd = light->getRenderData(nullptr, 0);
                if (rd && rd->shadowCamera && rd->shadowCamera->node()) {
                    const Matrix4 shadowVP = rd->shadowCamera->projectionMatrix()
                        * rd->shadowCamera->node()->worldTransform().inverse();

                    // NDC to UV into the face's viewport (its own map or its atlas rect), as the
                    // cascades do; the spot cookie projection shares it.
                    light->setShadowViewProjection(
                        LightCamera::viewportProjectionBias(rd->shadowViewport) * shadowVP);
                }
            }
        }
    }
}

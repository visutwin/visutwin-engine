// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2025
//
#include "shadowRendererDirectional.h"

#include <array>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <optional>

#include "lightCamera.h"
#include "renderPassShadowDirectional.h"
#include "renderPassVsmBlur.h"
#include "renderer.h"
#include "shadowCasterFiltering.h"
#include "scene/frustumUtils.h"
#include "shadowMap.h"
#include "shadowRenderer.h"
#include "framework/components/render/renderComponent.h"
#include "scene/graphNode.h"
#include "scene/meshInstance.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    ShadowRendererDirectional::ShadowRendererDirectional(const std::shared_ptr<GraphicsDevice>& device,
        ShadowRenderer* shadowRenderer)
        : _shadowRenderer(shadowRenderer), _device(device)
    {
    }

    void ShadowRendererDirectional::generateSplitDistances(Light* light, const float nearDist, const float farDist)
    {
        float* distances = light->shadowCascadeDistancesData();
        const int numCascades = light->numCascades();
        const float distribution = light->cascadeDistribution();

        // Fill all 4 with farDist as default
        for (int i = 0; i < 4; ++i) {
            distances[i] = farDist;
        }

        for (int i = 1; i < numCascades; ++i) {
            const float fraction = static_cast<float>(i) / static_cast<float>(numCascades);
            const float linearDist = nearDist + (farDist - nearDist) * fraction;
            const float logDist = nearDist * std::pow(farDist / std::max(nearDist, 0.001f), fraction);
            distances[i - 1] = linearDist + (logDist - linearDist) * distribution;
        }
        distances[numCascades - 1] = farDist;
    }

    namespace
    {
        // Aligns the shadow camera's -Z with the light: the light emits along -Y.
        Quaternion shadowCameraRotation(const Light& light)
        {
            const Quaternion lightRotation = light.node() ? light.node()->rotation() : Quaternion();
            return lightRotation * Quaternion::fromEulerAngles(-90.0f, 0.0f, 0.0f);
        }

        /// A cascade's shadow camera, when the light has render data for it.
        struct CascadeCamera
        {
            LightRenderData* renderData = nullptr;
            Camera* camera = nullptr;
            GraphNode* node = nullptr;
        };

        std::optional<CascadeCamera> cascadeCamera(ShadowRenderer& shadowRenderer, Light* light, Camera* camera,
            const int cascade)
        {
            LightRenderData* renderData = shadowRenderer.getLightRenderData(light, camera, cascade);
            if (!renderData || !renderData->shadowCamera) {
                return std::nullopt;
            }
            Camera* shadowCam = renderData->shadowCamera.get();
            GraphNode* node = shadowCam->node();
            if (!node) {
                return std::nullopt;
            }
            return CascadeCamera{renderData, shadowCam, node};
        }

        /// The world-space bounding sphere of the camera frustum between two depths:
        /// the corners' centroid, and the farthest corner from it.
        void frustumSliceSphere(Camera& camera, const Matrix4& cameraWorld, const float nearDist,
            const float farDist, Vector3& center, float& radius)
        {
            auto frustumPoints = camera.getFrustumCorners(nearDist, farDist);
            center = Vector3(0.0f);
            for (int i = 0; i < 8; ++i) {
                frustumPoints[i] = cameraWorld.transformPoint(frustumPoints[i]);
                center = center + frustumPoints[i];
            }
            center = center * (1.0f / 8.0f);

            radius = 0.0f;
            for (int i = 0; i < 8; ++i) {
                const float dist = (frustumPoints[i] - center).length();
                if (dist > radius) {
                    radius = dist;
                }
            }
        }

        // Pixel-aligns the lateral position (not depth) to avoid shadow swimming.
        Vector3 snapToShadowTexels(const Vector3& center, const float radius, const int resolution,
            const Matrix4& shadowRotMat)
        {
            if (resolution <= 0 || radius <= 0.0f) {
                return center;
            }
            const float sizeRatio = 0.25f * static_cast<float>(resolution) / radius;
            const Vector3 right = Vector3(shadowRotMat.getColumn(0));
            const Vector3 up = Vector3(shadowRotMat.getColumn(1));
            const Vector3 forward = Vector3(shadowRotMat.getColumn(2));
            const float x = std::ceil(center.dot(up) * sizeRatio) / sizeRatio;
            const float y = std::ceil(center.dot(right) * sizeRatio) / sizeRatio;
            const float z = center.dot(forward);
            return up * x + right * y + forward * z;
        }

        // An orthographic camera over the cascade's sphere, a million units back along the light
        // for the cull; fitDepthRange tightens it.
        void placeWideShadowCamera(const CascadeCamera& cascade, const Quaternion& rotation,
            const Vector3& center, const float radius)
        {
            cascade.node->setRotation(rotation);
            cascade.node->setPosition(center);
            cascade.node->translateLocal(0.0f, 0.0f, 1000000.0f);

            cascade.camera->setProjection(ProjectionType::Orthographic);
            cascade.camera->setOrthoHeight(radius);
            cascade.camera->setNearClip(0.01f);
            cascade.camera->setFarClip(2000000.0f);
            cascade.camera->setAspectRatio(1.0f);
        }

        /// The scene's casters for the light, with their world bounds: taken once, because every
        /// cascade tests them twice. Filled even for a caster that is not culled, whose bounds
        /// the depth fit still needs.
        void collectDirectionalCasters(std::vector<ShadowCasterBounds>& casters, ComponentRegistry* registry,
            const Camera* camera, const Light* light)
        {
            static thread_local std::vector<MeshInstance*> collected;
            collected.clear();
            casters.clear();
            collectShadowCasters(collected, registry, camera);
            for (auto* meshInstance : collected) {
                if (!meshInstance || !meshInstance->visible() || !meshInstance->castsFor(light) ||
                    !shouldRenderShadowMeshInstanceIgnoringVisibility(meshInstance)) {
                    continue;
                }
                casters.push_back({meshInstance, meshInstance->aabb(), meshInstance->cull()});
            }
        }

        /// The union of the casters' bounds inside the frustum (an unculled caster always
        /// counts); nullopt when none is.
        std::optional<BoundingBox> casterBounds(const std::vector<ShadowCasterBounds>& casters, const Frustum& frustum)
        {
            std::optional<BoundingBox> bounds;
            for (const auto& caster : casters) {
                // The frustum test, for a caster that is culled at all.
                if (caster.cull && !isVisibleInFrustum(frustum, caster.aabb)) {
                    continue;
                }
                if (!bounds) {
                    bounds = caster.aabb;
                } else {
                    bounds->add(caster.aabb);
                }
            }
            return bounds;
        }

        // Places the camera at the texel-snapped `center`, near plane just behind the box along
        // the light, far clip at the box's depth span.
        // DEVIATION: depths are measured from the centre, not from the wide camera a million
        // units back, which floats cannot place precisely enough (the camera jittered).
        void fitDepthRange(const CascadeCamera& cascade, const Vector3& center, const BoundingBox& fitAabb)
        {
            const Matrix4 rotation = Matrix4::trs(Vector3(0.0f), cascade.node->rotation(), Vector3(1.0f));
            const Vector3 axis(rotation.getColumn(2));   // local +Z: toward the light
            const Vector3 c = fitAabb.center() - center;
            const Vector3 h = fitAabb.halfExtents();
            float depthMin = 1e30f;
            float depthMax = -1e30f;
            for (int i = 0; i < 8; ++i) {
                const Vector3 corner = c + h * Vector3(
                    (i & 1) ? 1.0f : -1.0f,
                    (i & 2) ? 1.0f : -1.0f,
                    (i & 4) ? 1.0f : -1.0f);
                const float z = corner.dot(axis);
                if (z < depthMin) depthMin = z;
                if (z > depthMax) depthMax = z;
            }
            cascade.node->setPosition(center);
            cascade.node->translateLocal(0.0f, 0.0f, depthMax + 0.1f);
            cascade.camera->setFarClip(depthMax - depthMin + 0.2f);
        }

        // Records the casters against the FITTED frustum for the pass. Not the sweep's set: its
        // camera is a million units back and its side planes disagree on cascade edges.
        void recordFittedCasters(const CascadeCamera& cascade, const std::vector<ShadowCasterBounds>& casters,
            const int frame)
        {
            auto& visibleCasters = cascade.renderData->visibleCasters;
            visibleCasters.clear();
            cascade.renderData->visibleCastersFrame = frame;
            const Frustum fittedFrustum = buildCameraFrustum(cascade.camera, cascade.node);
            for (const auto& caster : casters) {
                if (caster.cull && !isVisibleInFrustum(fittedFrustum, caster.aabb)) {
                    continue;
                }
                visibleCasters.push_back(caster.meshInstance);
            }
        }

        // Empty texels around the shadow bounds, which receivers outside them sample (clamped).
        constexpr int kBoundsBorderTexels = 2;

        /// The half extent of the projection of a box with half extents `h` on a unit axis.
        float projectExtent(const Vector3& axis, const Vector3& h)
        {
            return std::abs(axis.getX()) * h.getX() + std::abs(axis.getY()) * h.getY() +
                std::abs(axis.getZ()) * h.getZ();
        }

        // The cascade's viewport-scaled shadow matrix, into the light's palette.
        void storeCascadeShadowMatrix(Light& light, const int cascade, const CascadeCamera& cascadeCam,
            const Vector4& vp)
        {
            const Matrix4 shadowView = cascadeCam.node->worldTransform().inverse();
            const Matrix4 shadowVP = cascadeCam.camera->projectionMatrix() * shadowView;

            // LightCamera::viewportProjectionBias: the viewport rect, top-left origin, z to [0,1].
            const Matrix4 shadowMatrix = LightCamera::viewportProjectionBias(vp) * shadowVP;

            // Matrix4 is 64 bytes on every SIMD backend.
            float* palette = light.shadowMatrixPaletteData();
            std::memcpy(&palette[cascade * 16], &shadowMatrix, 64);
        }
    }

    void ShadowRendererDirectional::cull(Light* light, Camera* camera)
    {
        if (!light || !camera || !_shadowRenderer || light->type() != LightType::LIGHTTYPE_DIRECTIONAL) {
            return;
        }

        const float nearDist = camera->nearClip();
        const float farDist = std::min(camera->farClip(), light->shadowDistance());
        generateSplitDistances(light, nearDist, farDist);

        const Quaternion shadowRotation = shadowCameraRotation(*light);
        // The shadow camera's axes, for pixel alignment.
        const Matrix4 shadowRotMat = Matrix4::trs(Vector3(0.0f), shadowRotation, Vector3(1.0f));
        const Matrix4 cameraWorldMat = camera->node() ? camera->node()->worldTransform() : Matrix4::identity();

        const int cascadeCount = std::min(light->shadowCascadeCount(), 4);
        const float* distances = light->shadowCascadeDistances().data();

        // The casters, collected once for every cascade through the shared collector (which
        // includes batches, belonging to no component); per cascade only the frustum is left.
        static thread_local std::vector<ShadowCasterBounds> casters;
        collectDirectionalCasters(casters, _shadowRenderer->componentRegistry(), camera, light);

        // ── Pass 1: place each cascade's camera and measure its casters ──────────
        // The caster box is everything laterally inside the cascade at any depth, so a static
        // scene's fitted range does not move with the view (EVSM moments would drift).
        std::array<std::optional<BoundingBox>, 4> cascadeAabb{};
        std::array<Vector3, 4> cascadeCenter{};
        for (int cascade = 0; cascade < cascadeCount; ++cascade) {
            const auto cascadeCam = cascadeCamera(*_shadowRenderer, light, camera, cascade);
            if (!cascadeCam) {
                continue;
            }
            cascadeCam->renderData->shadowViewport = light->cascadeViewports()[cascade];
            cascadeCam->renderData->shadowScissor = light->cascadeViewports()[cascade];

            Vector3 center;
            float radius;
            frustumSliceSphere(*camera, cameraWorldMat, cascade == 0 ? nearDist : distances[cascade - 1],
                distances[cascade], center, radius);
            center = snapToShadowTexels(center, radius, light->shadowResolution(), shadowRotMat);
            placeWideShadowCamera(*cascadeCam, shadowRotation, center, radius);
            cascadeCenter[cascade] = center;

            cascadeAabb[cascade] = casterBounds(casters, buildCameraFrustum(cascadeCam->camera, cascadeCam->node));
        }

        // ── Pass 2: depth-range tightening, then the casters and the shadow matrix ─
        // PCSS scales its penumbra by the depth range, so under PCSS every cascade is tightened
        // to the union of the boxes and the softness does not jump as casters cross cascades.
        // Other types tighten per cascade, for depth precision.
        std::optional<BoundingBox> unionAabb;
        if (light->shadowType() == ShadowType::SHADOW_PCSS_32F) {
            for (int cascade = 0; cascade < cascadeCount; ++cascade) {
                if (!cascadeAabb[cascade]) {
                    continue;
                }
                if (!unionAabb) {
                    unionAabb = cascadeAabb[cascade];
                } else {
                    unionAabb->add(*cascadeAabb[cascade]);
                }
            }
        }

        const int frame = _device ? _device->renderVersion() : -1;
        for (int cascade = 0; cascade < cascadeCount; ++cascade) {
            const auto cascadeCam = cascadeCamera(*_shadowRenderer, light, camera, cascade);
            if (!cascadeCam) {
                continue;
            }
            // A cascade with no box (and no PCSS union) keeps pass 1's wide camera.
            if (const auto& fitAabb = unionAabb ? unionAabb : cascadeAabb[cascade]) {
                fitDepthRange(*cascadeCam, cascadeCenter[cascade], *fitAabb);
            }
            recordFittedCasters(*cascadeCam, casters, frame);
            storeCascadeShadowMatrix(*light, cascade, *cascadeCam, light->cascadeViewports()[cascade]);
        }
    }

    void ShadowRendererDirectional::cullBounds(Light* light)
    {
        if (!light || !_shadowRenderer || light->type() != LightType::LIGHTTYPE_DIRECTIONAL ||
            !light->shadowBounds()) {
            return;
        }
        const auto cascadeCam = cascadeCamera(*_shadowRenderer, light, nullptr, 0);
        if (!cascadeCam) {
            return;
        }
        const BoundingBox& bounds = *light->shadowBounds();

        // The light's axes: the shadow camera looks along the light, down its -Z.
        const Quaternion rotation = shadowCameraRotation(*light);
        const Matrix4 rotationMatrix = Matrix4::trs(Vector3(0.0f), rotation, Vector3(1.0f));
        const Vector3 right(rotationMatrix.getColumn(0));
        const Vector3 up(rotationMatrix.getColumn(1));
        const Vector3 lightDir = Vector3(rotationMatrix.getColumn(2)) * -1.0f;

        // The bounds in the light's frame, covered by a square for square texels.
        const Vector3& halfExtents = bounds.halfExtents();
        float halfSize = std::max({projectExtent(right, halfExtents), projectExtent(up, halfExtents), 1e-4f});
        const float halfDepth = projectExtent(lightDir, halfExtents);
        float x = bounds.center().dot(right);
        float y = bounds.center().dot(up);
        const float z = bounds.center().dot(lightDir);

        // The bounds map inside a border of empty texels. A VSM blur spreads the casters over
        // its radius, which the border has to be wider than.
        const int resolution = std::max(light->shadowResolution(), 4);
        const bool vsm = light->shadowType() == SHADOW_VSM_16F;
        const int borderTexels = vsm ? std::max(kBoundsBorderTexels, (light->vsmBlurSize() >> 1) + 1)
            : kBoundsBorderTexels;
        const float border = static_cast<float>(borderTexels) / static_cast<float>(resolution);
        const float size = 1.0f - 2.0f * border;
        LightRenderData* renderData = cascadeCam->renderData;
        renderData->shadowViewport = Vector4(border, border, size, size);
        renderData->shadowScissor = renderData->shadowViewport;

        // The centre snapped to whole texels, so a static caster's shadow does not shimmer
        // while the bounds move; the extent grows by the texel the snap can move it.
        const float texels = static_cast<float>(resolution) * size;
        halfSize *= texels / (texels - 1.0f);
        const float texelSize = 2.0f * halfSize / texels;
        x = std::round(x / texelSize) * texelSize;
        y = std::round(y / texelSize) * texelSize;
        const Vector3 center = right * x + up * y + lightDir * z;

        // Seen from far back along the light, so the cull keeps every caster toward it.
        placeWideShadowCamera(*cascadeCam, rotation, center, halfSize);

        static thread_local std::vector<ShadowCasterBounds> casters;
        collectDirectionalCasters(casters, _shadowRenderer->componentRegistry(), nullptr, light);
        const Frustum wideFrustum = buildCameraFrustum(cascadeCam->camera, cascadeCam->node);

        // Only the casters that start before the far end of the bounds: the ones behind it
        // cannot shadow it. The depth range reaches toward the light to the closest of them.
        const float farDepth = z + halfDepth;
        float nearDepth = z - halfDepth;
        std::erase_if(casters, [&](const ShadowCasterBounds& caster) {
            if (caster.cull && !isVisibleInFrustum(wideFrustum, caster.aabb)) {
                return true;
            }
            const float casterNear = caster.aabb.center().dot(lightDir) -
                projectExtent(lightDir, caster.aabb.halfExtents());
            if (casterNear > farDepth) {
                return true;
            }
            nearDepth = std::min(nearDepth, casterNear);
            return false;
        });

        // The depth range, a little larger than the casters' so neither plane clips them.
        cascadeCam->node->setPosition(center);
        cascadeCam->node->translateLocal(0.0f, 0.0f, z - nearDepth + 0.1f);
        cascadeCam->camera->setFarClip(farDepth - nearDepth + 0.2f);

        recordFittedCasters(*cascadeCam, casters, _device ? _device->renderVersion() : -1);
        storeCascadeShadowMatrix(*light, 0, *cascadeCam, renderData->shadowViewport);
        // No shadow distance: the map covers the bounds wherever the camera is.
        float* distances = light->shadowCascadeDistancesData();
        for (int i = 0; i < 4; ++i) {
            distances[i] = 1e30f;
        }
        // The world half size of the whole map, its border included, for PCSS.
        renderData->projectionCompensation = halfSize / size;
    }

    std::shared_ptr<RenderPass> ShadowRendererDirectional::getLightRenderPass(Light* light, Camera* camera,
        const int face, const bool clearRenderTarget)
    {
        // A light with shadow bounds renders one shadow for every camera, under no camera.
        if (!_shadowRenderer || !_device || !light || (!camera && !light->shadowBounds()) ||
            light->type() != LightType::LIGHTTYPE_DIRECTIONAL) {
            return nullptr;
        }

        const int faceCount = light->numShadowFaces();
        Camera* shadowCamera = nullptr;
        for (int f = 0; f < faceCount; ++f) {
            shadowCamera = _shadowRenderer->prepareFace(light, camera, f);
        }
        if (!shadowCamera) {
            return nullptr;
        }

        auto renderPass = std::make_shared<RenderPassShadowDirectional>(_device, light, camera, face,
            _shadowRenderer->componentRegistry(), _shadowRenderer);
        _shadowRenderer->setupRenderPass(renderPass.get(), shadowCamera, clearRenderTarget);
        return renderPass;
    }

    void ShadowRendererDirectional::buildNonClusteredRenderPasses(FrameGraph* frameGraph,
        const std::unordered_map<Camera*, std::vector<Light*>>& cameraDirShadowLights)
    {
        if (!frameGraph || !_shadowRenderer || !_device) {
            return;
        }

        for (const auto& [camera, lights] : cameraDirShadowLights) {
            for (auto* light : lights) {
                if (!light || light->type() != LightType::LIGHTTYPE_DIRECTIONAL) {
                    continue;
                }
                if (!_shadowRenderer->needsShadowRendering(light)) {
                    continue;
                }

                // One pass per light, looping over the cascades' viewports.
                auto renderPass = getLightRenderPass(light, camera, 0, true);
                if (renderPass) {
                    frameGraph->addRenderPass(renderPass);
                }

                // VSM: a separable blur of the moments, so the variance does not shimmer.
                if (light->shadowType() == SHADOW_VSM_16F && light->shadowMap()) {
                    ShadowMap* sm = light->shadowMap();
                    if (sm->blurTempTexture() && sm->blurTempRenderTarget() &&
                        !sm->renderTargets().empty()) {
                        const int resolution = light->shadowResolution();
                        // vsmBlurSize is total taps (odd); the kernel takes the half size.
                        const int filterSize = std::max(1, (light->vsmBlurSize() - 1) / 2);
                        // The blur must not mix moments across cascade quadrants.
                        const float tileSize = light->shadowCascadeCount() > 1 ? 0.5f : 1.0f;
                        // Pass 1 — horizontal: shadowTexture → blurTemp.
                        auto blurH = std::make_shared<RenderPassVsmBlur>(_device,
                            sm->shadowTexture(), sm->blurTempRenderTarget(),
                            resolution, true, filterSize, tileSize, light->vsmBlurMode() == BLUR_BOX);
                        // Pass 2 — vertical: blurTemp → shadowTexture.
                        auto blurV = std::make_shared<RenderPassVsmBlur>(_device,
                            sm->blurTempTexture(), sm->renderTargets()[0],
                            resolution, false, filterSize, tileSize, light->vsmBlurMode() == BLUR_BOX);
                        frameGraph->addRenderPass(blurH);
                        frameGraph->addRenderPass(blurV);
                    }
                }
            }
        }
    }
}

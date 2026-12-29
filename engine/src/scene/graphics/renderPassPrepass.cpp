// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#include "renderPassPrepass.h"

#include <algorithm>
#include <climits>
#include <utility>

#include "framework/components/camera/cameraComponent.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "scene/camera.h"
#include "scene/composition/layerComposition.h"
#include "scene/composition/renderAction.h"
#include "scene/constants.h"
#include "scene/graphNode.h"
#include "scene/layer.h"
#include "scene/materials/material.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/renderer/depthOnlyDraw.h"
#include "scene/renderer/renderer.h"
#include "scene/shader-lib/programLibrary.h"

#include <spdlog/spdlog.h>

namespace visutwin::canvas
{
    namespace
    {
        /**
         * Whether the instance's material WRITES depth, as the scene pass will. Alpha-tested materials
         * write it (holes come from the shadow program's opacity frontend). Not the shadow-caster test:
         * a non-caster still occludes on screen.
         */
        bool writesPrepassDepth(MeshInstance* meshInstance)
        {
            if (!meshInstance || !meshInstance->visible() || !meshInstance->mesh()) {
                return false;
            }
            if (meshInstance->node() && !meshInstance->node()->enabled()) {
                return false;
            }
            if (!meshInstance->mesh()->getVertexBuffer()) {
                return false;
            }
            const Material* material = meshInstance->material();
            if (!material) {
                return false;
            }
            const auto& depthState = material->depthState();
            return !depthState || depthState->depthWrite();
        }

        /// The composition slot of a sublayer, or -1 when the composition lacks it.
        int sublayerSlot(const LayerComposition& composition, const int layerId, const bool transparent)
        {
            const auto layer = composition.getLayerById(layerId);
            if (!layer) {
                return -1;
            }
            return transparent ? composition.getTransparentIndex(layer) : composition.getOpaqueIndex(layer);
        }

        /// The forward pass's viewport size for this camera on a target of this size, which the jitter
        /// is scaled by.
        std::pair<int, int> cameraViewportSize(const Camera& camera, const int targetWidth, const int targetHeight)
        {
            const auto clamp01 = [](const float v) { return std::clamp(v, 0.0f, 1.0f); };
            const Vector4& rect = camera.rect();
            const int x = std::clamp(static_cast<int>(clamp01(rect.getX()) * static_cast<float>(targetWidth)),
                0, std::max(targetWidth - 1, 0));
            const float topNorm = clamp01(clamp01(rect.getY()) + clamp01(rect.getW()));
            const int y = std::clamp(targetHeight - static_cast<int>(topNorm * static_cast<float>(targetHeight)),
                0, std::max(targetHeight - 1, 0));
            const int w = std::clamp(std::max(1, static_cast<int>(clamp01(rect.getZ()) * static_cast<float>(targetWidth))),
                1, std::max(targetWidth - x, 1));
            const int h = std::clamp(std::max(1, static_cast<int>(clamp01(rect.getW()) * static_cast<float>(targetHeight))),
                1, std::max(targetHeight - y, 1));
            return {w, h};
        }
    }

    RenderPassPrepass::RenderPassPrepass(const std::shared_ptr<GraphicsDevice>& device, Scene* scene, Renderer* renderer,
        CameraComponent* cameraComponent, Texture* sceneDepthTexture, const std::shared_ptr<RenderPassOptions>& options,
        const std::vector<RenderAction*>& actions, LayerComposition* composition)
        : RenderPass(device), _scene(scene), _renderer(renderer), _cameraComponent(cameraComponent),
          _sceneDepthTexture(sceneDepthTexture), _actions(actions), _composition(composition)
    {
        _name = "RenderPassPrepass";
        _requiresCubemaps = false;
        (void)_scene;
        setOptions(options);
    }

    void RenderPassPrepass::prepareShaders()
    {
        prepareDepthOnlyShaders(device());
    }

    void RenderPassPrepass::execute()
    {
        const auto gd = device();
        if (!gd || !_cameraComponent || !_renderer) {
            return;
        }
        auto* camera = _cameraComponent->camera();
        if (!camera || !camera->node()) {
            return;
        }
        const GraphicsDevice::DrawDeferralScope deferral(*gd,
            camera->deferUnreadyDraws() ? GraphicsDevice::DrawDeferral::Allowed : GraphicsDevice::DrawDeferral::Forbidden);

        const auto programLibrary = getProgramLibrary(gd);
        if (!programLibrary) {
            return;
        }

        // The depth the scene pass is about to write, drawn with the depth-only programs, for what reads
        // it before the scene pass (lighting-mode SSAO) and, under MSAA, for everything after it.
        DepthOnlyShaders shaders;
        shaders.plain = programLibrary->getShadowShader(nullptr, false);
        shaders.dynamicBatch = programLibrary->getShadowShader(nullptr, true);
        // The camera's clipping planes clip the depth the scene pass is paired with.
        shaders.cameraClip = &camera->clipping();
        shaders.materialShaders = true;
        // Levels of detail as the scene pass draws them.
        const Vector3 cameraPosition = camera->node() ? camera->node()->position() : Vector3();
        shaders.lodViewer = camera->node() ? &cameraPosition : nullptr;
        if (_renderer) {
            const Vector4 jitter = _renderer->ditherJitterFor(camera);
            shaders.lodJitter[0] = jitter.getX();
            shaders.lodJitter[1] = jitter.getY();
        }
        if (!shaders.plain) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                spdlog::warn("No depth-only shader for this device — the scene depth "
                    "prepass is disabled, and lighting-mode SSAO with it");
            }
            return;
        }

        // The pass bypasses materials for the common caster, so it sets the state itself. No depth bias:
        // read from the viewpoint that wrote it.
        gd->setMaterial(nullptr);
        gd->setShader(shaders.plain);
        static auto prepassBlendState = std::make_shared<BlendState>();
        static auto prepassDepthState = std::make_shared<DepthState>();
        gd->setBlendState(prepassBlendState);
        gd->setDepthState(prepassDepthState);
        gd->setDepthBias(0.0f, 0.0f, 0.0f);

        // With the frame's TAA jitter, as the forward pass: TAA reprojects from this depth.
        const Matrix4 viewProjection = prepassViewProjection(*gd, *camera, renderTarget().get());

        forEachPrepassMeshInstance(*_renderer, *_cameraComponent, _actions, _composition,
            [&](MeshInstance* meshInstance) {
                drawDepthOnly(gd.get(), programLibrary.get(), meshInstance, viewProjection, shaders);
            });
    }

    void forEachPrepassMeshInstance(Renderer& renderer, CameraComponent& cameraComponent,
        const std::vector<RenderAction*>& actions, LayerComposition* composition,
        const std::function<void(MeshInstance*)>& visit)
    {
        Camera* camera = cameraComponent.camera();
        if (!camera || !camera->node()) {
            return;
        }
        // Only the sublayers before the depth layer (all of them without one), from the frame's cull
        // sets as the scene pass draws them.
        int depthSlot = INT_MAX;
        if (composition) {
            const int opaqueSlot = sublayerSlot(*composition, LAYERID_DEPTH, false);
            const int transparentSlot = sublayerSlot(*composition, LAYERID_DEPTH, true);
            if (opaqueSlot >= 0) {
                depthSlot = opaqueSlot;
            }
            if (transparentSlot >= 0) {
                depthSlot = std::min(depthSlot, transparentSlot);
            }
        }

        for (const RenderAction* action : actions) {
            if (!action || !action->layer || action->camera != &cameraComponent ||
                action->layer->id() == LAYERID_DEPTH) {
                continue;
            }
            if (composition) {
                const int slot = sublayerSlot(*composition, action->layer->id(), action->transparent);
                if (slot < 0 || slot >= depthSlot) {
                    continue;
                }
            }
            const auto& culled = renderer.culledInstances(camera, camera->node(), action->layer);
            const auto& meshInstances = action->transparent ? culled.transparent : culled.opaque;
            for (auto* meshInstance : meshInstances) {
                if (writesPrepassDepth(meshInstance)) {
                    visit(meshInstance);
                }
            }
        }
    }

    Matrix4 prepassViewProjection(GraphicsDevice& device, Camera& camera, const RenderTarget* target)
    {
        Matrix4 projection = camera.projectionMatrix();
        if (camera.jitter() > 0.0f) {
            const int targetWidth = std::max(target ? target->width() : device.size().first, 1);
            const int targetHeight = std::max(target ? target->height() : device.size().second, 1);
            const auto [viewportWidth, viewportHeight] = cameraViewportSize(camera, targetWidth, targetHeight);
            const auto [jitterX, jitterY] = camera.jitterOffset(device.renderVersion(), viewportWidth, viewportHeight);
            projection.setElement(2, 0, projection.getElement(2, 0) + jitterX);
            projection.setElement(2, 1, projection.getElement(2, 1) + jitterY);
        }
        const Matrix4 view = camera.node() ? camera.node()->worldTransform().inverse() : Matrix4::identity();
        return projection * view;
    }

    void RenderPassPrepass::after()
    {
        RenderPass::after();
        if (const auto gd = device(); gd && _sceneDepthTexture) {
            gd->setSceneDepthMap(_sceneDepthTexture);
        }
    }
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.02.2026
//
#include "renderPassShadowDirectional.h"

#include <string>
#include <vector>

#include "core/scopedTimer.h"
#include "framework/components/render/renderComponent.h"
#include "framework/batching/skinBatchInstance.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "scene/graphNode.h"
#include "scene/materials/standardMaterial.h"
#include "scene/morph.h"
#include "scene/shader-lib/programLibrary.h"
#include "shadowRenderer.h"
#include "depthOnlyDraw.h"
#include "shadowCasterFiltering.h"
#include "spdlog/spdlog.h"
#include "scene/frustumUtils.h"

namespace visutwin::canvas
{
    RenderPassShadowDirectional::RenderPassShadowDirectional(const std::shared_ptr<GraphicsDevice>& device,
        Light* light, Camera* camera, const int face, ComponentRegistry* registry,
        const ShadowRenderer* shadowRenderer)
        : RenderPass(device), _light(light), _camera(camera), _shadowRenderer(shadowRenderer),
          _graphicsDevice(device), _face(face), _registry(registry)
    {
        _requiresCubemaps = false;
        _name = "RenderPassShadowDirectional";
        if (_light && _light->node()) {
            _name += "-" + _light->node()->name();
        }
        _name += "-face" + std::to_string(_face);
    }

    void RenderPassShadowDirectional::prepareShaders()
    {
        if (_graphicsDevice && _light) {
            // As execute() asks for them.
            prepareDepthOnlyShaders(_graphicsDevice, _light->shadowType() == SHADOW_VSM_16F);
        }
    }

    void RenderPassShadowDirectional::precompile()
    {
        runPrecompileDraws([this] { execute(); });
    }

    void RenderPassShadowDirectional::execute()
    {
        if (!_graphicsDevice || !_light) {
            return;
        }
        const ScopedMilliseconds shadowTimer(_graphicsDevice->frameCounters().shadowMapTime);
        // A shadow rendered once must be complete; a realtime one catches up next frame.
        const GraphicsDevice::DrawDeferralScope deferral(*_graphicsDevice, _light->shadowUpdateMode() == ShadowUpdateType::SHADOWUPDATE_REALTIME
            ? GraphicsDevice::DrawDeferral::Allowed : GraphicsDevice::DrawDeferral::Forbidden);

        auto programLibrary = getProgramLibrary(_graphicsDevice);
        if (!programLibrary) {
            return;
        }

            // The light decides VSM, not a scene flag.
        const bool vsm = _light->shadowType() == SHADOW_VSM_16F;
        auto shadowShader = programLibrary->getShadowShader(nullptr, false, false, false, false, false, vsm);
        auto shadowShaderDynBatch = programLibrary->getShadowShader(nullptr, true, false, false, false, false, vsm);
        if (!shadowShader) {
            // Without a shader the map stays cleared and every shadow silently vanishes: say so once.
            static bool warned = false;
            if (!warned) {
                warned = true;
                spdlog::warn("No shadow shader for this device — directional "
                    "shadows are disabled");
            }
            return;
        }
        // The other variants are fetched lazily by drawDepthOnly.
        DepthOnlyShaders shaders;
        shaders.plain = shadowShader;
        shaders.dynamicBatch = shadowShaderDynBatch;
        shaders.vsm = vsm;
        // Levels of detail as the camera this shadow is fitted to sees them (shadow bounds: the
        // frame's shadow-fit camera).
        GraphNode* viewNode = _camera ? _camera->node() : nullptr;
        const Vector3 viewPosition = viewNode ? viewNode->position() : Vector3();
        shaders.lodViewer = viewNode ? &viewPosition : (_shadowRenderer ? _shadowRenderer->lodViewer() : nullptr);

        _graphicsDevice->setShader(shadowShader);

        // The shadow pass bypasses materials, so it sets blend and depth itself.
        static auto shadowBlendState = std::make_shared<BlendState>();   // default: no blend, color writes on
        static auto shadowDepthState = std::make_shared<DepthState>();   // default: depth test+write enabled
        _graphicsDevice->setBlendState(shadowBlendState);
        _graphicsDevice->setDepthState(shadowDepthState);

        // Hardware polygon-offset bias, slope-scaled.
        {
            // Light::shadowBias() is negative, so this is positive (away from the light). PCSS
            // biases in the shader; an offset on top eats contact shadows.
            const float bias = (_light->shadowType() == SHADOW_PCSS_32F)
                ? 0.0f : _light->shadowBias() * -1000.0f;
            _graphicsDevice->setDepthBias(bias, bias, 0.0f);
        }

        const int texSize = _light->shadowResolution();

        // Each cascade with its own viewport and scissor.
        const int faceCount = _light->numShadowFaces();
        for (int face = 0; face < faceCount; ++face) {
            LightRenderData* rd = _light->getRenderData(_camera, face);
            if (!rd || !rd->shadowCamera || !rd->shadowCamera->node()) {
                continue;
            }

            Camera* shadowCam = rd->shadowCamera.get();

            const Vector4& vpRect = rd->shadowViewport;
            const float vpX = vpRect.getX() * static_cast<float>(texSize);
            const float vpY = vpRect.getY() * static_cast<float>(texSize);
            const float vpW = vpRect.getZ() * static_cast<float>(texSize);
            const float vpH = vpRect.getW() * static_cast<float>(texSize);

            _graphicsDevice->setViewport(vpX, vpY, vpW, vpH);
            _graphicsDevice->setScissor(
                static_cast<int>(vpX), static_cast<int>(vpY),
                static_cast<int>(vpW), static_cast<int>(vpH));

            const Matrix4 viewProjection = shadowCam->projectionMatrix()
                * shadowCam->node()->worldTransform().inverse();

            // The list the fit prepared against this fitted frustum, if this frame's (it holds
            // raw pointers); otherwise collect and cull here with the same collector.
            if (rd->visibleCastersFrame == _graphicsDevice->renderVersion()) {
                for (auto* meshInstance : rd->visibleCasters) {
                    if (drawDepthOnly(_graphicsDevice.get(), programLibrary.get(), meshInstance,
                            viewProjection, shaders, shadowCam)) {
                        _graphicsDevice->frameCounters().shadowDrawCalls++;
                    }
                }
                continue;
            }

            // Built only on this path: the prepared list needs no frustum.
            const Frustum shadowFrustum = buildCameraFrustum(shadowCam, shadowCam->node());
            std::vector<MeshInstance*> casters;
            collectShadowCasters(casters, _registry, _camera);
            for (auto* meshInstance : casters) {
                if (!meshInstance || !meshInstance->visible() || !meshInstance->castsFor(_light)) {
                    continue;
                }
                if (!shouldRenderShadowMeshInstance(meshInstance, shadowCam, shadowFrustum)) {
                    continue;
                }

                if (drawDepthOnly(_graphicsDevice.get(), programLibrary.get(), meshInstance,
                        viewProjection, shaders, shadowCam)) {
                    _graphicsDevice->frameCounters().shadowDrawCalls++;
                }
            }
        }
    }
}

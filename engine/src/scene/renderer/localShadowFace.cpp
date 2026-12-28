// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.09.2026
//
#include "localShadowFace.h"

#include <memory>
#include <vector>

#include <spdlog/spdlog.h>

#include "depthOnlyDraw.h"
#include "shadowCasterFiltering.h"
#include "scene/shader-lib/slangShaders.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/shader.h"
#include "scene/camera.h"
#include "scene/frustumUtils.h"
#include "scene/graphNode.h"
#include "scene/graphics/quadRender.h"
#include "scene/light.h"
#include "scene/meshInstance.h"
#include "scene/shader-lib/programLibrary.h"

namespace visutwin::canvas
{
    namespace
    {
        // programs/clear-depth.slang: a fullscreen triangle at depth 1.0, no colour output.
        std::shared_ptr<Shader> clearDepthShader(GraphicsDevice* device)
        {
            return getOrCreateSlangShader(device, "clear-depth");
        }
    }

    void prepareLocalShadowShaders(const std::shared_ptr<GraphicsDevice>& device, const bool clearsRects,
        const bool vsm)
    {
        if (!device) {
            return;
        }
        prepareDepthOnlyShaders(device, vsm);
        if (clearsRects) {
            (void)clearDepthShader(device.get());
        }
    }

    bool bindLocalShadowState(GraphicsDevice* device, ProgramLibrary* programLibrary,
        const Light* light, DepthOnlyShaders& shaders, const bool vsm)
    {
        if (!device || !programLibrary || !light) {
            return false;
        }
        auto shadowShader = programLibrary->getShadowShader(nullptr, false, false, false, false, false, vsm);
        auto shadowShaderDynBatch = programLibrary->getShadowShader(nullptr, true, false, false, false, false, vsm);
        if (!shadowShader) {
            // Without a shader the map stays cleared and every shadow silently vanishes: say so once.
            static bool warned = false;
            if (!warned) {
                warned = true;
                spdlog::warn("No shadow shader for this device — local-light "
                    "shadows are disabled");
            }
            return false;
        }
        // The other variants are fetched lazily by drawDepthOnly.
        shaders.plain = shadowShader;
        shaders.dynamicBatch = shadowShaderDynBatch;
        shaders.vsm = vsm;

        // Clear the previous pass's material binding before the backend resolves its state.
        device->setMaterial(nullptr);
        device->setShader(shadowShader);

        // The shadow pass bypasses materials, so it sets blend and depth itself.
        static auto shadowBlendState = std::make_shared<BlendState>();   // default: no blend, color writes on
        static auto shadowDepthState = std::make_shared<DepthState>();   // default: depth test+write enabled
        device->setBlendState(shadowBlendState);
        device->setDepthState(shadowDepthState);

        // Positive polygon offset (the internal bias is negative), skipped for omni (relative
        // bias in the forward shader), PCSS and VSM.
        const bool skipHardwareBias = light->shadowType() == SHADOW_PCSS_32F || vsm ||
            light->type() == LightType::LIGHTTYPE_OMNI;
        const float bias = skipHardwareBias ? 0.0f : light->shadowBias() * -1000.0f;
        device->setDepthBias(bias, bias, 0.0f);
        return true;
    }

    void drawLocalShadowFace(GraphicsDevice* device, ProgramLibrary* programLibrary,
        DepthOnlyShaders& shaders, Light* light, const int face, Camera* shadowCamera,
        ComponentRegistry* registry)
    {
        if (!device || !programLibrary || !light || !shadowCamera || !shadowCamera->node()) {
            return;
        }
        // A shadow rendered once must be complete; a realtime one catches up next frame.
        const GraphicsDevice::DrawDeferralScope deferral(*device, light->shadowUpdateMode() == ShadowUpdateType::SHADOWUPDATE_REALTIME
            ? GraphicsDevice::DrawDeferral::Allowed : GraphicsDevice::DrawDeferral::Forbidden);

        const Matrix4 viewProjection = shadowCamera->projectionMatrix()
            * shadowCamera->node()->worldTransform().inverse();

        // The face's casters as the light's cull prepared them, if this frame's (raw pointers).
        LightRenderData* renderData = light->getRenderData(nullptr, face);
        if (renderData && renderData->visibleCastersFrame == device->renderVersion()) {
            for (auto* meshInstance : renderData->visibleCasters) {
                if (drawDepthOnly(device, programLibrary, meshInstance, viewProjection, shaders, shadowCamera)) {
                    device->frameCounters().shadowDrawCalls++;
                }
            }
            return;
        }

        // No list for this frame: collect and cull here with the same collector.
        const Frustum shadowFrustum = buildCameraFrustum(shadowCamera, shadowCamera->node());
        std::vector<MeshInstance*> casters;
        collectShadowCasters(casters, registry);
        for (auto* meshInstance : casters) {
            if (!meshInstance || !meshInstance->visible() || !meshInstance->castsFor(light)) {
                continue;
            }
            if (!shouldRenderShadowMeshInstance(meshInstance, shadowCamera, shadowFrustum)) {
                continue;
            }
            if (drawDepthOnly(device, programLibrary, meshInstance, viewProjection, shaders, shadowCamera)) {
                device->frameCounters().shadowDrawCalls++;
            }
        }
    }

    void clearDepthRect(GraphicsDevice* device, const Vector4& rect)
    {
        if (!device) {
            return;
        }
        const auto shader = clearDepthShader(device);
        if (!shader) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                spdlog::warn("No depth-clear shader for this device — atlas shadow "
                    "slots are not cleared between renders");
            }
            return;
        }
        // ALWAYS + write: every covered texel takes 1.0. Cull off.
        static auto clearDepthState = [] {
            auto state = std::make_shared<DepthState>();
            state->setFunc(CompareFunction::Always);
            return state;
        }();
        static auto clearBlendState = std::make_shared<BlendState>();
        device->setMaterial(nullptr);
        device->setBlendState(clearBlendState);
        device->setDepthState(clearDepthState);
        device->setDepthBias(0.0f, 0.0f, 0.0f);
        const CullMode previousCull = device->cullMode();
        device->setCullMode(CullMode::CULLFACE_NONE);
        QuadRender quad(shader);
        quad.render(&rect, &rect);
        device->setCullMode(previousCull);
    }

    void prepareClearDepthShader(GraphicsDevice* device)
    {
        if (device) {
            (void)clearDepthShader(device);
        }
    }

    void clearDepthInPass(GraphicsDevice* device)
    {
        if (!device) {
            return;
        }
        const auto shader = clearDepthShader(device);
        if (!shader) {
            return;
        }
        static auto clearDepthState = [] {
            auto state = std::make_shared<DepthState>();
            state->setFunc(CompareFunction::Always);
            return state;
        }();
        // the colour attachments keep what the earlier layers drew
        static auto noColorWrites = [] {
            auto state = std::make_shared<BlendState>();
            state->setRedWrite(false);
            state->setGreenWrite(false);
            state->setBlueWrite(false);
            state->setAlphaWrite(false);
            return state;
        }();
        device->setMaterial(nullptr);
        device->setBlendState(noColorWrites);
        device->setDepthState(clearDepthState);
        device->setDepthBias(0.0f, 0.0f, 0.0f);
        const CullMode previousCull = device->cullMode();
        device->setCullMode(CullMode::CULLFACE_NONE);
        QuadRender quad(shader);
        quad.render();
        device->setCullMode(previousCull);
    }
}

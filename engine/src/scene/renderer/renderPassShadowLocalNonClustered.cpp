// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 06.12.2025
//
#include "renderPassShadowLocalNonClustered.h"

#include <vector>

#include <spdlog/spdlog.h>

#include "core/scopedTimer.h"
#include "framework/components/render/renderComponent.h"
#include "framework/batching/batchManager.h"
#include "framework/batching/skinBatchInstance.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include <scene/graphNode.h>
#include "scene/light.h"
#include "scene/morph.h"
#include "scene/shader-lib/programLibrary.h"
#include "depthOnlyDraw.h"
#include "localShadowFace.h"
#include "shadowCasterFiltering.h"
#include "scene/frustumUtils.h"

namespace visutwin::canvas
{
    RenderPassShadowLocalNonClustered::RenderPassShadowLocalNonClustered(const std::shared_ptr<GraphicsDevice>& device,
        ShadowRenderer* shadowRenderer, Light* light, int face, bool applyVsm): RenderPass(device),
          _shadowRenderer(shadowRenderer),
          _light(light),
          _graphicsDevice(device),
          _face(face),
          _applyVsm(applyVsm) {

        _requiresCubemaps = false;

        _shadowCamera = shadowRenderer->prepareFace(light, nullptr, face);

        // Cleared: the target holds this one face.
        shadowRenderer->setupRenderPass(this, _shadowCamera, true);

        if (light->node()) {
            _name = _name + "-" + light->node()->name();
        }
    }

    void RenderPassShadowLocalNonClustered::prepareShaders()
    {
        prepareLocalShadowShaders(_graphicsDevice, false, _applyVsm && _light->shadowType() == SHADOW_VSM_16F);
    }

    void RenderPassShadowLocalNonClustered::precompile()
    {
        runPrecompileDraws([this] { execute(); });
    }

    void RenderPassShadowLocalNonClustered::execute()
    {
        if (!_graphicsDevice || !_shadowCamera || !_shadowCamera->node()) {
            return;
        }
        const ScopedMilliseconds shadowTimer(_graphicsDevice->frameCounters().shadowMapTime);
        auto programLibrary = getProgramLibrary(_graphicsDevice);
        if (!programLibrary) {
            return;
        }
        // The light's own map, cleared by the load action; the face fills all of it.
        DepthOnlyShaders shaders;
        // A VSM spot's map holds EVSM moments of distance / range.
        const bool vsm = _applyVsm && _light->shadowType() == SHADOW_VSM_16F;
        if (!bindLocalShadowState(_graphicsDevice.get(), programLibrary.get(), _light, shaders, vsm)) {
            return;
        }
        shaders.lodViewer = _shadowRenderer->lodViewer();
        // The whole map, set explicitly: a splat caster sizes footprints by the viewport.
        if (const auto& target = renderTarget()) {
            _graphicsDevice->setViewport(0.0f, 0.0f, static_cast<float>(target->width()),
                static_cast<float>(target->height()));
            _graphicsDevice->setScissor(0, 0, target->width(), target->height());
        }
        drawLocalShadowFace(_graphicsDevice.get(), programLibrary.get(), shaders,
            _light, _face, _shadowCamera, _shadowRenderer->componentRegistry());
    }
}

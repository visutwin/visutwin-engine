// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#include "shadowRenderer.h"

#include "lightCamera.h"
#include "renderer.h"

namespace visutwin::canvas
{
    bool ShadowRenderer::needsShadowRendering(const Light* light) const {
        // PURE: never consume a SHADOWUPDATE_THISFRAME request here, or a culled light loses the
        // shadow it asked for. Renderer::consumeOneShotShadows consumes after the graph build.
        return light->enabled() && light->castShadows()
            && light->shadowUpdateMode() != ShadowUpdateType::SHADOWUPDATE_NONE
            && light->visibleThisFrame();
    }

    Camera* ShadowRenderer::prepareFace(Light* light, Camera* camera, int face) {
        LightType type = light->type();
        LightRenderData* lightRenderData = getLightRenderData(light, camera, face);
        Camera* shadowCam = lightRenderData->shadowCamera.get();

        int renderTargetIndex = type == LightType::LIGHTTYPE_DIRECTIONAL ? 0 : face;
        shadowCam->setRenderTarget(light->shadowMap()->renderTargets()[renderTargetIndex]);

        return shadowCam;
    }

    void ShadowRenderer::setupRenderPass(RenderPass* renderPass, Camera* shadowCamera, bool clearRenderTarget)
    {
        std::shared_ptr<RenderTarget> rt = shadowCamera->renderTarget();
        renderPass->init(rt);

        renderPass->depthStencilOps()->clearDepthValue = 1.0f;
        renderPass->depthStencilOps()->clearDepth = clearRenderTarget;

        if (rt->depthBuffer()) {
            renderPass->depthStencilOps()->storeDepth = true;
        } else {
            renderPass->colorOps()->clearValue = shadowCamera->clearColor();
            renderPass->colorOps()->clear = clearRenderTarget;
            renderPass->depthStencilOps()->storeDepth = false;
        }

        renderPass->setRequiresCubemaps(false);
    }

    LightRenderData* ShadowRenderer::getLightRenderData(Light* light, Camera* camera, int face)
    {
        return light->getRenderData(light->type() == LightType::LIGHTTYPE_DIRECTIONAL ? camera : nullptr, face);
    }

    std::unique_ptr<Camera> ShadowRenderer::createShadowCamera(ShadowType shadowType, LightType type, int face)
    {
        auto shadowCam = std::unique_ptr<Camera>(LightCamera::create("ShadowCamera", type, face));

        const ShadowTypeInfo* shadowInfo = &shadowTypeInfo.at(shadowType);
        assert(shadowInfo != nullptr);
        const bool isVsm = shadowInfo ? shadowInfo->vsm : false;
        const bool isPcf = shadowInfo ? shadowInfo->pcf : false;

        if (isVsm) {
            shadowCam->setClearColor(Color(0, 0, 0, 0));
        } else {
            shadowCam->setClearColor(Color(1, 1, 1, 1));
        }

        shadowCam->setClearDepthBuffer(true);
        shadowCam->setClearStencilBuffer(false);

        shadowCam->setClearColorBuffer(!isPcf);

        return shadowCam;
    }
}

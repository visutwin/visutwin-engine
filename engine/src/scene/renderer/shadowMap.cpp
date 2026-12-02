// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2025
//
#include "shadowMap.h"

#include <algorithm>

#include <spdlog/spdlog.h>

#include "scene/constants.h"
#include "scene/light.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/texture.h"

namespace visutwin::canvas
{
    std::shared_ptr<ShadowMap> ShadowMap::createAtlas(
        const std::shared_ptr<Texture>& atlas,
        const std::shared_ptr<RenderTarget>& atlasTarget)
    {
        auto shadowMap = std::make_shared<ShadowMap>();
        shadowMap->_shadowTexture = atlas;               // shared (owned by the atlas)
        for (int face = 0; face < 6; ++face) {
            shadowMap->_renderTargets.push_back(atlasTarget);
        }
        return shadowMap;
    }

    std::unique_ptr<ShadowMap> ShadowMap::create(GraphicsDevice* device, Light* light)
    {
        if (!device || !light) {
            return nullptr;
        }

        const ShadowType shadowType = light->shadowType();
        const auto& info = shadowTypeInfo.at(shadowType);

        auto shadowMap = std::make_unique<ShadowMap>();

        const bool isOmni = (light->type() == LightType::LIGHTTYPE_OMNI);

        // Clamped here too: a Light built without a device is not clamped by its setter.
        const int limit = isOmni ? device->maxCubeMapSize() : device->maxTextureSize();
        const int resolution = std::min(light->shadowResolution(), limit);
        if (resolution != light->shadowResolution()) {
            spdlog::warn("ShadowMap: requested {} exceeds this device's limit of {} — "
                "allocating {}", light->shadowResolution(), limit, resolution);
        }

        // Omni: a cube map; others 2D.
        TextureOptions depthOptions;
        depthOptions.name = isOmni ? "OmniShadowCube" : "ShadowMap";
        depthOptions.profilerHint = TexHint::TEXHINT_SHADOWMAP;
        depthOptions.width = static_cast<uint32_t>(resolution);
        depthOptions.height = static_cast<uint32_t>(resolution);
        depthOptions.format = info.format;
        depthOptions.mipmaps = false;
        // PCF compares per tap (nearest); VSM filters its moments (linear).
        depthOptions.minFilter = info.pcf ? FilterMode::FILTER_NEAREST : FilterMode::FILTER_LINEAR;
        depthOptions.magFilter = info.pcf ? FilterMode::FILTER_NEAREST : FilterMode::FILTER_LINEAR;
        depthOptions.cubemap = isOmni;
        shadowMap->_shadowTexture = std::make_shared<Texture>(device, depthOptions);
        shadowMap->_shadowTexture->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        shadowMap->_shadowTexture->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);

        // Directional 1 (cascades are viewport rects), spot 1, omni 6.
        const int faceCount = (light->type() == LightType::LIGHTTYPE_DIRECTIONAL)
            ? 1 : light->numShadowFaces();
        for (int face = 0; face < faceCount; ++face) {
            RenderTargetOptions rtOptions;
            rtOptions.graphicsDevice = device;
            rtOptions.name = "ShadowMapRT-face" + std::to_string(face);
            rtOptions.face = face;  // Cubemap face index (used by Metal render pass for slice selection)

            if (info.pcf) {
                rtOptions.depthBuffer = shadowMap->_shadowTexture.get();
                rtOptions.depth = true;
            } else {
                // VSM renders moments into colour.
                rtOptions.colorBuffer = shadowMap->_shadowTexture.get();
                rtOptions.depth = true;
            }

            shadowMap->_renderTargets.push_back(device->createRenderTarget(rtOptions));
        }

        // VSM: the blur's ping-pong texture, no depth buffer.
        if (info.vsm) {
            TextureOptions tempOptions;
            tempOptions.name = "ShadowMapVsmBlurTemp";
            tempOptions.profilerHint = TexHint::TEXHINT_SHADOWMAP;
            tempOptions.width = static_cast<uint32_t>(resolution);
            tempOptions.height = static_cast<uint32_t>(resolution);
            tempOptions.format = info.format;
            tempOptions.mipmaps = false;
            tempOptions.minFilter = FilterMode::FILTER_LINEAR;
            tempOptions.magFilter = FilterMode::FILTER_LINEAR;
            shadowMap->_blurTempTexture = std::make_shared<Texture>(device, tempOptions);
            shadowMap->_blurTempTexture->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
            shadowMap->_blurTempTexture->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);

            RenderTargetOptions blurRtOptions;
            blurRtOptions.graphicsDevice = device;
            blurRtOptions.name = "ShadowMapVsmBlurTempRT";
            blurRtOptions.colorBuffer = shadowMap->_blurTempTexture.get();
            blurRtOptions.depth = false;
            shadowMap->_blurTempRenderTarget = device->createRenderTarget(blurRtOptions);
        }

        return shadowMap;
    }
}

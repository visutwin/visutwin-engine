// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 25.04.2026
//
// Separable 1D gaussian blur of EVSM moments (RGB of an RGBA16F source; alpha written 1.0), over
// QuadRender, with the direction as a uniform.
//
#include "renderPassVsmBlur.h"

#include "scene/shader-lib/slangShaders.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/shader.h"
#include "platform/graphics/texture.h"
#include "scene/graphics/quadRender.h"

namespace visutwin::canvas
{
    namespace
    {
        // Two vec4s, so the Metal and std140 layouts agree.
        struct VsmBlurUniforms
        {
            float invResolutionAndDirection[4];  // xy = 1/resolution, zw = blur direction
            float params[4];                     // x = filterSize, y = cascade tile size, z = 1 for a box blur
        };

        std::shared_ptr<Shader> vsmBlurShader(GraphicsDevice* device)
        {
            return getOrCreateSlangShader(device, "vsm-blur");
        }
    }

    RenderPassVsmBlur::RenderPassVsmBlur(const std::shared_ptr<GraphicsDevice>& device,
        Texture* sourceTexture,
        const std::shared_ptr<RenderTarget>& targetRenderTarget,
        const int shadowResolution,
        const bool horizontal,
        const int filterSize,
        const float cascadeTileSize,
        const bool box)
        : RenderPass(device),
          _sourceTexture(sourceTexture),
          _shadowResolution(shadowResolution),
          _horizontal(horizontal),
          _filterSize(filterSize),
          _cascadeTileSize(cascadeTileSize),
          _box(box)
    {
        _requiresCubemaps = false;
        _name = horizontal ? "RenderPassVsmBlurH" : "RenderPassVsmBlurV";

        init(targetRenderTarget);
        // Every pixel of the rect is written, so no clear.
        if (colorOps()) {
            colorOps()->clear = false;
        }
        if (depthStencilOps()) {
            depthStencilOps()->clearDepth = false;
            depthStencilOps()->storeDepth = false;
        }
    }

    void RenderPassVsmBlur::prepareShaders()
    {
        if (const auto dev = device()) {
            (void)vsmBlurShader(dev.get());
        }
    }

    void RenderPassVsmBlur::execute()
    {
        auto dev = device();
        if (!dev || !_sourceTexture || _shadowResolution <= 0) {
            return;
        }

        auto shader = vsmBlurShader(dev.get());
        if (!shader) {
            return;
        }

        const float invResolution = 1.0f / static_cast<float>(_shadowResolution);
        VsmBlurUniforms uniforms{};
        uniforms.invResolutionAndDirection[0] = invResolution;
        uniforms.invResolutionAndDirection[1] = invResolution;
        uniforms.invResolutionAndDirection[2] = _horizontal ? 1.0f : 0.0f;
        uniforms.invResolutionAndDirection[3] = _horizontal ? 0.0f : 1.0f;
        uniforms.params[0] = static_cast<float>(_filterSize);
        uniforms.params[1] = _cascadeTileSize;
        uniforms.params[2] = _box ? 1.0f : 0.0f;

        // Reset the state the shadow draws left: their depth test would act on an undefined depth
        // buffer here, and their cull mode could cull the fullscreen triangle.
        dev->setBlendState(BlendState::noBlend());
        dev->setCullMode(CullMode::CULLFACE_NONE);
        dev->setDepthState(DepthState::noDepth());
        dev->setStencilState(nullptr, nullptr);

        QuadRender quad(shader);
        quad.setTexture(0, _sourceTexture);
        quad.setUniforms(uniforms);
        quad.render();
    }
}

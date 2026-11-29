// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
// A motion-vector map shown over the window, for VISUTWIN_MOTION_VECTORS=2: a texel the pass
// wrote is drawn as its motion around mid grey (red = u, green = v, twenty screen widths to
// the full range, blue full), and one it left alone dark. The map is asked of the camera every
// frame: the camera frame recreates it when it is rebuilt or resized.
#pragma once

#include <memory>

#include "framework/components/camera/cameraComponent.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/texture.h"
#include "scene/camera.h"
#include "scene/graphics/renderPassShaderQuad.h"

namespace visutwin::canvas
{
    class MotionVectorPreviewPass final : public RenderPassShaderQuad
    {
    public:
        MotionVectorPreviewPass(const std::shared_ptr<GraphicsDevice>& device, CameraComponent* camera)
            : RenderPassShaderQuad(device), _graphicsDevice(device.get()), _camera(camera)
        {
        }

        void prepareShaders() override
        {
            if (!shader()) {
                useSlangSource("example-motion-vector-preview", kSource);
            }
        }

        void execute() override
        {
            prepareShaders();
            // Held for the draw: the camera keeps the map weakly.
            const auto map = _camera && _camera->camera()
                ? _camera->camera()->motionVectorMap(_graphicsDevice->renderVersion()) : nullptr;
            if (!map) {
                return;
            }
            setQuadTextureBinding(0, map.get());
            RenderPassShaderQuad::execute();
        }

    private:
        static constexpr const char* kSource = R"slang(
import vtquad;
#include "bindings.slang"

VT_DECLARE_QUAD_INPUT0(motionTexture)

[shader("vertex")]
QuadVarying previewVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

[shader("fragment")]
float4 previewFragment(QuadVarying input) : SV_Target0
{
    const float4 texel = motionTexture.SampleLevel(input.uv, 0.0);
    if (texel.a < 0.5) {
        return float4(0.03, 0.03, 0.03, 1.0);
    }
    return float4(saturate(0.5 + texel.xy * 10.0), 1.0, 1.0);
}
)slang";

        GraphicsDevice* _graphicsDevice;
        CameraComponent* _camera;
    };
}

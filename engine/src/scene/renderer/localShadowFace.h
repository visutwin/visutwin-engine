// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.09.2026
//
#pragma once

#include <memory>

#include "core/math/vector4.h"

namespace visutwin::canvas
{
    class Camera;
    class ComponentRegistry;
    class GraphicsDevice;
    class Light;
    class ProgramLibrary;
    class Shader;
    struct DepthOnlyShaders;

    /**
     * Binds what every local shadow pass draws with: the depth-only shader, plain blend and
     * depth, and the light's polygon offset (not for omni, PCSS or VSM, which bias in the
     * shader). `vsm` writes EVSM moments of the distance. False, said once, without a shader.
     */
    bool bindLocalShadowState(GraphicsDevice* device, ProgramLibrary* programLibrary,
        const Light* light, DepthOnlyShaders& shaders, bool vsm = false);

    /// Creates bindLocalShadowState's programs and, for the atlas pass, clearDepthRect's, for
    /// prepareShaders().
    void prepareLocalShadowShaders(const std::shared_ptr<GraphicsDevice>& device, bool clearsRects,
        bool vsm = false);

    /**
     * Draws `light`'s face `face` into the bound target and viewport, from the list its cull
     * prepared this frame, else a culled sweep. Shared by both local shadow passes.
     */
    void drawLocalShadowFace(GraphicsDevice* device, ProgramLibrary* programLibrary,
        DepthOnlyShaders& shaders, Light* light, int face, Camera* shadowCamera,
        ComponentRegistry* registry);

    /**
     * Clears `rect` (pixels) of the bound depth target to 1.0 inside the pass, with a depth-1
     * triangle under ALWAYS: the atlas keeps one-shot shadows beside it. Restores viewport and
     * scissor; the caller re-binds its depth state and shader.
     */
    void clearDepthRect(GraphicsDevice* device, const Vector4& rect);

    /**
     * Clears the bound target's depth to 1.0 within the viewport, inside a pass with colour
     * attachments, colour writes off: a layer's `clearDepthBuffer` mid-pass.
     */
    void clearDepthInPass(GraphicsDevice* device);

    /// Creates the shader clearDepthInPass draws with, for a pass's prepareShaders().
    void prepareClearDepthShader(GraphicsDevice* device);
}

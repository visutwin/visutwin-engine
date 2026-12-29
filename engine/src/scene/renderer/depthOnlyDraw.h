// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2026
//
#pragma once

#include <memory>

#include "core/math/matrix4.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Camera;
    class ClipPlanes;
    class MeshInstance;
    class ProgramLibrary;
    class Shader;

    /**
     * The depth-only shader variants a pass may need, fetched lazily, for one execute(). A
     * caster without an opacity frontend shares the pass's own variant.
     */
    struct DepthOnlyShaders
    {
        // The variant the pass binds before the loop and every branch restores.
        std::shared_ptr<Shader> plain;
        std::shared_ptr<Shader> dynamicBatch;
        std::shared_ptr<Shader> skinned;
        std::shared_ptr<Shader> morphed;
        std::shared_ptr<Shader> skinnedMorphed;
        std::shared_ptr<Shader> instanced;
        std::shared_ptr<Shader> instancedColor;
        // The gsplat-render shadow variant matching `vsm`.
        std::shared_ptr<Shader> gsplat;
        // Every variant writes EVSM moments (a VSM light's shadow pass).
        bool vsm = false;
        // The camera's clipping planes, which clip the casters too; null for a shadow pass.
        const ClipPlanes* cameraClip = nullptr;
        // Draw a material with its Material::depthShader: the depth prepass, whose depth must match
        // the scene pass's. A shadow pass keeps the depth-only program.
        bool materialShaders = false;
        // Where visibility ranges are measured from: the pass's camera, or the camera a
        // shadow is rendered for. Null applies no range.
        const Vector3* lodViewer = nullptr;
        // The crossfade's noise offset: the camera's dither jitter for the prepass (so it
        // matches the forward pass), zero for a shadow.
        float lodJitter[2] = {0.0f, 0.0f};
    };

    /**
     * Draws one mesh instance depth-only with `viewProjection`: picks the shadow program for
     * its deformation path, binds what that path needs, binds the material only when its
     * opacity decides the depth, draws and restores the pass's shader. The caller owns blend,
     * depth, bias, viewport and the choice of which instances reach here.
     */
    /// Returns whether it drew, for FrameCounters::shadowDrawCalls. A gaussian splat is drawn
    /// only with `camera` given and the viewport set (its footprint needs both).
    bool drawDepthOnly(GraphicsDevice* device, ProgramLibrary* programLibrary,
        MeshInstance* meshInstance, const Matrix4& viewProjection, DepthOnlyShaders& shaders,
        Camera* camera = nullptr);

    /// Creates the plain and dynamic-batch depth-only programs, for prepareShaders(); the
    /// deformation variants stay lazy.
    void prepareDepthOnlyShaders(const std::shared_ptr<GraphicsDevice>& device, bool vsm = false);
}

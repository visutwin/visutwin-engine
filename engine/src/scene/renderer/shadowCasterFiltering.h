// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.02.2026
//
#pragma once

#include <memory>
#include <vector>

#include "core/math/primitives.h"
#include "core/shape/boundingBox.h"

namespace visutwin::canvas
{
    class Camera;
    class CameraComponent;
    class ComponentRegistry;
    class Material;
    class MeshInstance;
    class ProgramLibrary;
    class RenderComponent;
    class Shader;

    // Component, entity and camera-layer checks for shadow casting, with the camera's
    // component resolved once per sweep.
    class ShadowCasterComponentFilter
    {
    public:
        ShadowCasterComponentFilter(ComponentRegistry* registry, const Camera* camera);
        [[nodiscard]] bool accepts(const RenderComponent* renderComponent) const;

    private:
        // A lightmap bake camera takes casters from every layer (see accepts).
        bool _everyLayer = false;
        const CameraComponent* _cameraComponent = nullptr;
    };

    // Collects every shadow caster in `registry` (null: none): enabled render components' mesh
    // instances plus the batch mesh instances. Appends. Pass the `camera` drawn or fitted for
    // (layer filter). Every caster sweep goes through here (AGENTS.md).
    void collectShadowCasters(std::vector<MeshInstance*>& casters, ComponentRegistry* registry,
        const Camera* camera = nullptr);

    // The caster rules that depend on no camera (castShadow, node state, geometry), for a
    // caller doing its own visibility test. Blending is not a caster rule.
    bool shouldRenderShadowMeshInstanceIgnoringVisibility(MeshInstance* meshInstance);

    // A caster with its bounds, so a light's bounds test runs over one contiguous array.
    struct ShadowCasterBounds
    {
        MeshInstance* meshInstance = nullptr;
        // World bounds; collectLightIndependentShadowCasters takes them only when `cull` is set.
        BoundingBox aabb;
        // MeshInstance::cull(): a caster with culling off is in every list, untested.
        bool cull = true;
    };

    // The scene's casters through every rule that depends on neither a light nor a camera,
    // with their bounds; clears `casters` first and keeps collection order.
    void collectLightIndependentShadowCasters(std::vector<ShadowCasterBounds>& casters,
        ComponentRegistry* registry);

    // The mesh-level caster rules, the frustum included.
    bool shouldRenderShadowMeshInstance(MeshInstance* meshInstance, Camera* shadowCamera);

    // With the shadow camera's frustum built once by the caller.
    bool shouldRenderShadowMeshInstance(MeshInstance* meshInstance, Camera* shadowCamera,
        const Frustum& shadowFrustum);

    // The material a shadow draw must bind for this caster (masked or shadow-dithered: its
    // opacity decides the depth), or null.
    const Material* shadowFrontendMaterial(MeshInstance* meshInstance);

    // The shadow program for one caster. `cached` is the pass's variant for this vertex stage,
    // used and filled only for a caster with no frontend and no clipping. `clipPlanes`: its
    // ClipPlaneSets.
    std::shared_ptr<Shader> shadowCasterShader(ProgramLibrary* programLibrary,
        const Material* frontendMaterial, std::shared_ptr<Shader>& cached,
        bool dynamicBatch = false, bool skinning = false, bool morphing = false,
        bool instancing = false, bool instancingColor = false, bool vsm = false, uint32_t clipPlanes = 0);
}

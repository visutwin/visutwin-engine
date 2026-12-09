// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2025
//
#pragma once

#include <memory>
#include <span>
#include <vector>

#include "core/math/color.h"
#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "scene/constants.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Material;
    class Mesh;
    class Texture;

    /**
     * CPU lightmap baker: per UV1 texel, direct light with hard shadow rays plus ray-traced ambient
     * occlusion, against a SIMD BVH of the registered occluders, stored linear in RGBA8, with optional
     * bounces of indirect light (lightmapBounce.h) across the targets of one bake; a reference for
     * GpuLightmapper.
     *
     * DEVIATION: upstream bakes on the GPU only.
     */
    class Lightmapper
    {
    public:
        struct Light
        {
            LightType type = LightType::LIGHTTYPE_DIRECTIONAL;
            Vector3 direction{0.0f, -1.0f, 0.0f};   // world, points FROM light (directional/spot)
            Vector3 position{0.0f, 0.0f, 0.0f};     // world (point/spot)
            Color color{1.0f, 1.0f, 1.0f, 1.0f};
            float intensity = 1.0f;
            float range = 0.0f;                     // point/spot (0 = infinite for directional)
            float innerConeCos = 0.76604444f;       // spot: cos 40 deg, LightComponent's default
            float outerConeCos = 0.70710678f;       // spot: cos 45 deg
            bool castShadows = true;

            // Soft shadows: the shadow ray is jittered over a bakeArea-degree cone (equivalent to N rotated
            // copies of the light). DIRECTIONAL ONLY.
            int bakeNumSamples = 1;
            float bakeArea = 0.0f;                  // degrees of spread, 0 = hard shadows
        };

        struct Options
        {
            int lightmapSize = 256;
            Color ambient{0.0f, 0.0f, 0.0f, 1.0f};  // flat ambient added everywhere
            bool ambientOcclusion = true;
            int aoSamples = 16;                     // hemisphere rays per texel
            float aoRadius = 4.0f;                  // AO ray max distance (world units)
            Color skyColor{0.0f, 0.0f, 0.0f, 1.0f}; // color added by unoccluded AO rays
            int dilatePixels = 4;                   // seam-fill iterations

            // > 0 replaces lightmapSize: nextPow2(sqrt(sum of the three face areas) * multiplier), capped.
            float sizeMultiplier = 0.0f;
            int maxResolution = 1024;

            // Ambient from ambientBakeNumSamples N.L-weighted rays over the top ambientBakeSpherePart, shaped:
            //   ao = saturate(((ao - 0.5) * max(contrast + 1, 0)) + 0.5 + brightness)
            bool ambientBake = false;
            int ambientBakeNumSamples = 20;
            float ambientBakeSpherePart = 0.4f;
            float ambientBakeOcclusionContrast = 0.0f;
            float ambientBakeOcclusionBrightness = 0.0f;

            // range is the spatial sigma in texels, smoothness the intensity sigma.
            bool filterEnabled = false;
            float filterRange = 10.0f;
            float filterSmoothness = 0.2f;

            /// Bounces of indirect light gathered across the targets of one bake (DEVIATION: upstream
            /// has no GI). The targets reflect their baked light; an occluder that is not a target
            /// reflects the direct light shaded where a ray hits it.
            int bounces = 0;
            /// Gather rays per texel and bounce.
            int bounceSamples = 64;
        };

        struct Target
        {
            const Mesh* mesh = nullptr;
            Matrix4 worldTransform;
            /// Its diffuse colour and map reflect the bounces; none reflects 0.5 grey.
            const Material* material = nullptr;
        };

        explicit Lightmapper(GraphicsDevice* device);

        void addLight(const Light& light) { _lights.push_back(light); }
        /// World-space ray blockers; include every caster, targets too. The material colours the light
        /// an occluder that is not a target reflects in bounces; the mesh must outlive the bake.
        void addOccluder(const Mesh& mesh, const Matrix4& worldTransform, const Material* material = nullptr);
        void clear();

        /// Returns the uploaded texture, or nullptr on failure.
        std::shared_ptr<Texture> bake(const Mesh& target, const Matrix4& worldTransform,
            const Options& options);

        /// One texture per target, in order (nullptr where a target fails). Bounces need the targets
        /// baked together: each reflects the light the others baked.
        std::vector<std::shared_ptr<Texture>> bake(std::span<const Target> targets, const Options& options);

    private:
        struct Tri { Vector3 a, b, c; };

        GraphicsDevice* _device;
        std::vector<Light> _lights;
        std::vector<Tri> _occluders;   // world-space triangles for ray casting
        std::vector<Target> _occluderMeshes;   // the same, as meshes, for the bounces
    };
}

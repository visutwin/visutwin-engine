// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.08.2026
//
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "core/math/quaternion.h"

#include "core/math/color.h"
#include "core/math/vector3.h"
#include "core/shape/boundingBox.h"
#include "framework/ownedEntity.h"

namespace visutwin::canvas
{
    class Engine;
    class Entity;
    class LightComponent;
    class Layer;
    class MeshInstance;
    class RenderTarget;
    class Texture;
    struct LightmapImage;

    /**
     * GPU lightmap baker: each target mesh is rasterized in UV space into its own lightmap while the
     * ordinary lit pipeline shades it, so occlusion comes from shadow maps, not rays. The bake rides
     * the frame graph over several frames (one camera and private layer per target, additive
     * accumulation), then the lightmaps are denoised / dilated and applied.
     *
     * Usage: bake(), then update() once per frame after Engine::render() until it returns true.
     *
     * DEVIATIONS: no BAKE_COLORDIR (no directional-lightmap path); the bake spans several frames
     * instead of one call; lightmaps are always RGBA16F linear, baked texels marked by alpha; the
     * optional seam stitch and gutter fill.
     */
    class GpuLightmapper
    {
    public:
        struct Options
        {
            /// Per-mesh resolution from world bounds; `lightmapSize` when zero.
            float lightmapSizeMultiplier = 1.0f;
            int lightmapMaxResolution = 2048;
            int lightmapSize = 256;

            /// One private layer per target from this id: keep the range clear of the app's layers.
            int baseLayerId = 200;

            /// Directional lights are baked as N copies rotated within a `directionalBakeArea`-degree
            /// cone, for a soft shadow. One frame per sample.
            int directionalBakeNumSamples = 1;
            float directionalBakeArea = 0.0f;

            /// Ambient occlusion via virtual lights, one frame per sample.
            bool ambientBake = false;
            int ambientBakeNumSamples = 1;        // clamped to 1..255
            float ambientBakeSpherePart = 0.4f;   // clamped to 0.001..1
            float ambientBakeOcclusionContrast = 0.0f;
            float ambientBakeOcclusionBrightness = 0.0f;

            /// Bilateral denoise before the dilate.
            bool lightmapFilterEnabled = false;
            float lightmapFilterRange = 10.0f;
            float lightmapFilterSmoothness = 0.2f;

            /// Stitches the seams between charts (lightmapSeams.h): a smooth surface cut in the atlas
            /// reads the same from both sides. Each lightmap is read back and finished on the CPU,
            /// which blocks; implies `gutterFill`. A mesh not in the packed layout is only filled.
            bool seamStitch = false;
            /// Fills every texel outside the charts from the nearest charts (push-pull) in place of
            /// the dilate, on the CPU as above.
            bool gutterFill = false;
            /// Bounces of indirect light added to the baked direct light (lightmapBounce.h): a CPU
            /// gather over every target, finished on the CPU as above. 0 bakes direct light only.
            int bounces = 0;
            /// Gather rays per texel and bounce.
            int bounceSamples = 64;

            /// What the bake cameras look at from `bakeCameraDistance`: only steers directional shadow
            /// fitting (the UV-space vertex stage ignores the camera). Cover the whole scene.
            Vector3 bakeCameraTarget{0.0f, 0.0f, 0.0f};
            float bakeCameraDistance = 100.0f;
        };

        explicit GpuLightmapper(Engine* engine);
        ~GpuLightmapper();

        GpuLightmapper(const GpuLightmapper&) = delete;
        GpuLightmapper& operator=(const GpuLightmapper&) = delete;

        /// Takes effect over the next rendered frames; call update() after every Engine::render().
        void bake(const std::vector<MeshInstance*>& targets, const Options& options);
        void bake(const std::vector<MeshInstance*>& targets) { bake(targets, Options{}); }

        /// Call once per frame AFTER Engine::render(). Returns true on the frame the bake completes
        /// and the lightmaps are applied.
        bool update();

        /// True while a bake is queued or rendering.
        bool baking() const { return _pending; }

        /// Baked textures, one per target, in the order passed to bake().
        const std::vector<std::shared_ptr<Texture>>& lightmaps() const { return _lightmaps; }

        /// Detaches (or reattaches) the baked lightmaps, for A/B toggles.
        void setLightmapsEnabled(bool enabled);

    private:
        /// What the frame about to render bakes.
        enum class Phase
        {
            AmbientLight,          // the ambient alone, into the lightmaps
            AmbientOcclusion,      // one ambient virtual light, into the occlusion targets
            Direct,                // the bake lights (plus the ambient without ambientBake)
            DirectionalSample,     // one soft-shadow copy of the directional lights
            Done
        };

        // bake()'s stages, in order.
        /// One target's lightmap, render target, private layer and camera (none without a mesh).
        void prepareTarget(size_t index);
        Entity* createBakeCamera(const Layer& layer, const std::shared_ptr<RenderTarget>& renderTarget);
        /// Every scene light reaches the bake layers; a MASK_BAKE light casts shadows.
        void widenLightsForBake();
        void prepareDirectionalSamples();
        void setupAmbientLight();
        std::vector<int> bakeLayerIds() const;

        void startPhase(Phase phase, int sample);
        void configureCameras(bool occlusionTargets, bool clear, bool accumulate);
        /// Each MASK_BAKE light back to its authored enabled state ANDed with `keep`; every other
        /// light off, since only bake lights reach a lightmap.
        template <typename Predicate>
        void enableSceneLights(Predicate keep);
        void restoreSceneLights();
        void prepareAmbientSample(int index);
        void prepareDirectionalSample(int index);

        // Offline quad passes (programs/lightmap-filter.slang).
        void applyAmbientOcclusion();
        /// Denoise or dilate into the temporary target, then dilate back.
        void postprocessLightmaps();
        /// The stitch and fill of one lightmap, replacing its texture; false when it could not be read back.
        bool readLightmap(size_t index, LightmapImage& image) const;
        void addBounces(std::vector<LightmapImage>& images) const;
        void finishOnCpu(size_t index, LightmapImage& image);
        const std::shared_ptr<RenderTarget>& tempTarget(int size);

        void destroyBakeNodes();

        Engine* _engine = nullptr;
        Options _options;
        bool _pending = false;
        Phase _phase = Phase::Done;
        int _sample = 0;

        std::vector<MeshInstance*> _targets;
        std::vector<std::shared_ptr<Texture>> _lightmaps;
        // Parallel to _cameras (a target without a mesh has none).
        std::vector<std::shared_ptr<RenderTarget>> _targetsRT;
        std::vector<std::shared_ptr<Texture>> _occlusionTextures;
        std::vector<std::shared_ptr<RenderTarget>> _occlusionRT;
        std::vector<std::shared_ptr<Layer>> _layers;
        std::vector<OwnedEntity> _cameras;
        std::map<int, std::pair<std::shared_ptr<Texture>, std::shared_ptr<RenderTarget>>> _tempTargets;

        std::vector<uint32_t> _originalMasks;
        std::vector<std::pair<LightComponent*, std::vector<int>>> _lightLayerBackup;
        std::vector<std::pair<LightComponent*, uint32_t>> _lightMaskBackup;
        // Cleared for the bake, which fits its own shadows.
        std::vector<std::pair<LightComponent*, std::optional<BoundingBox>>> _lightShadowBoundsBackup;
        // Each light's own enabled flag (restored at the end) and whether its authored mask has
        // MASK_BAKE, decided up front because the bake rewrites the mask.
        struct LightEnabledBackup
        {
            LightComponent* light = nullptr;
            bool enabled = false;
            bool bakes = false;
        };
        std::vector<LightEnabledBackup> _lightEnabledBackup;

        OwnedEntity _ambientLightEntity;
        LightComponent* _ambientLight = nullptr;

        // Authored rotation, intensity and luminance of the directionals baked as copies.
        std::vector<std::tuple<LightComponent*, Quaternion, float, float>> _directionalLights;
        int _dirSampleCount = 0;
    };
}

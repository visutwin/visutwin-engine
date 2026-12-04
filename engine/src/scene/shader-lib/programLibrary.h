// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.10.2025
//
#pragma once

#include "shaderChunks.h"

#include "scene/clipPlanes.h"
#include <algorithm>
#include <array>
#include <future>
#include <memory>
#include <unordered_map>
#include <string>
#include <vector>

#include "core/hash.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/lightingBlock.h"
#include "platform/graphics/pipelineCompileQueue.h"
#include "scene/materials/material.h"
#include "scene/materials/standardMaterial.h"
#include "scene/shader-lib/slangShaders.h"

namespace visutwin::canvas
{
    struct ProgramLibraryTestAccess;   // defined by tests/shaderCompositionTests.cpp

    /// Resolves and caches the forward and shadow variants: one Slang library per program, its
    /// feature words specialised per variant, keyed on the feature set and chunk overrides.
    class ProgramLibrary
    {
    public:
        explicit ProgramLibrary(const std::shared_ptr<GraphicsDevice>& device);
        ~ProgramLibrary();

        /**
         * Starts compiling, on compile threads, the run-time Slang programs the forward (and,
         * for a `shadowCaster`, shadow) variants of `material` need: a material or registry
         * with chunk overrides, or every program under VISUTWIN_SLANG_RUNTIME. Returns how
         * many compiles it started. A later resolution waits for a program still compiling.
         */
        int requestSlangPrograms(const Material* material, bool shadowCaster);
        /// Programs requestSlangPrograms started that are still compiling.
        [[nodiscard]] int pendingSlangPrograms() const { return _programQueue ? _programQueue->pending() : 0; }
        /**
         * While set, a variant whose program is still compiling resolves to null and is not
         * cached (Engine::precompile's first frame-graph pass). Setting it resets the count of
         * skipped resolutions.
         */
        void setSkipCompilingPrograms(bool skip)
        {
            _skipCompilingPrograms = skip;
            if (skip) {
                _skippedVariants = 0;
            }
        }
        /// The variant resolutions skipped since setSkipCompilingPrograms(true).
        [[nodiscard]] int skippedVariants() const { return _skippedVariants; }
        /// Variant resolutions left null while their program compiled for a draw that may wait
        /// (GraphicsDevice::programsMayDefer).
        [[nodiscard]] uint64_t deferredVariants() const { return _deferredVariants; }

        /// The forward chunk registry (Slang overrides of the forward and shadow chunk files).
        /// Material::setShaderChunk overrides win over it.
        ShaderChunks& chunks() { return _chunks; }
        const ShaderChunks& chunks() const { return _chunks; }

        // instancing / instancingColor / instanceLightmap come from the draw's mesh instance,
        // not the material.
        std::shared_ptr<Shader> getForwardShader(const Material* material, bool transparentPass,
                                                    bool dynamicBatch = false, bool skinning = false,
                                                    bool morphing = false, bool instancing = false,
                                                    bool instancingColor = false, bool instanceLightmap = false,
                                                    bool screenSpace = false, uint32_t clipPlanes = 0);
        /// The frame switches as one word; a new switch must be added here or it changes no
        /// variant for a material already drawn.
        uint64_t forwardFrameBits() const;
        /// Whether a forward shader was resolved for the material as it is now, under these
        /// frame switches (the draw's own flags are not considered).
        bool forwardShaderResolved(const Material* material, uint64_t frameBits) const;
        /// How many forward variants this library has built.
        uint64_t forwardVariantsCreated() const { return _forwardVariantsCreated; }

        // The caster's material decides the shadow frontend (alpha test, shadow dither); null
        // gives the plain depth-only variant.
        std::shared_ptr<Shader> getShadowShader(const Material* material = nullptr,
                                                bool dynamicBatch = false, bool skinning = false,
                                                bool morphing = false, bool instancing = false,
                                                bool instancingColor = false, bool vsm = false,
                                                uint32_t clipPlanes = 0);

        /// The motion-vector variant for one draw; every draw of it binds a motion palette
        /// (motionVectorDraw.h).
        std::shared_ptr<Shader> getMotionShader(const Material* material = nullptr,
                                                bool dynamicBatch = false, bool skinning = false,
                                                bool morphing = false, bool instancing = false,
                                                bool instancingColor = false, uint32_t clipPlanes = 0);

        /// Creates the two depth-only programs (plain and dynamic-batch) every depth-only pass
        /// binds, once per chunk registry state. For a pass's prepareShaders().
        void prepareDepthOnlyShaders(bool vsm);

        /// The shader watcher's half for the forward and shadow programs: rebuilds every program
        /// whose sources moved and swaps its cached variants' code in place. Returns the number
        /// of variants reloaded.
        int reloadChangedPrograms();

        // Whether this caster's material needs that frontend, and so must be bound for the shadow draw.
        static bool shadowNeedsMaterial(const Material* material);

        void bindMaterial(const std::shared_ptr<GraphicsDevice>& device, const Material* material, bool transparentPass,
                          bool dynamicBatch = false, bool skinning = false, bool morphing = false,
                          bool instancing = false, bool instancingColor = false, bool instanceLightmap = false,
                          bool screenSpace = false, uint32_t clipPlanes = 0);

        // Skybox materials compile with VT_FEATURE_SKY_CUBEMAP.
        void setSkyCubemapAvailable(bool value) { _skyCubemapAvailable = value; }

        // VT_FEATURE_PLANAR_REFLECTION_DEPTH_PASS: outputs the distance from the reflection plane.
        void setPlanarReflectionDepthPass(bool value) { _planarReflectionDepthPass = value; }

        // The UV-space lightmap bake variant.
        void setLightmapBakePass(bool value) { _lightmapBakePass = value; }

        // Accumulating bake pass: the ambient is dropped, the first pass wrote it.
        void setLightmapBakeAccumulate(bool value) { _lightmapBakeAccumulate = value; }

        // VT_FEATURE_DEBUG_PASS; which quantity is a runtime uniform.
        void setDebugPassEnabled(bool value) { _debugPassEnabled = value; }

        void setLocalShadowsEnabled(bool value) { _localShadowsEnabled = value; }

        void setOmniShadowsEnabled(bool value) { _omniShadowsEnabled = value; }

        // A spot with a 2D cookie / an omni with a cube cookie (VT_FEATURE_COOKIE_2D / _CUBE).
        void setCookie2DEnabled(bool value) { _cookie2DEnabled = value; }
        void setCookieCubeEnabled(bool value) { _cookieCubeEnabled = value; }

        // VT_FEATURE_VSM_SHADOWS for the forward program; a shadow variant takes VSM from its
        // own light, never from this switch.
        void setVsmShadowsEnabled(bool value) { _vsmShadowsEnabled = value; }

        void setPcssShadowsEnabled(bool value) { _pcssShadowsEnabled = value; }

        // The directional PCF kernel: one tap / 5x5 instead of 3x3.
        void setPcf1ShadowsEnabled(bool value) { _pcf1ShadowsEnabled = value; }
        void setPcf5ShadowsEnabled(bool value) { _pcf5ShadowsEnabled = value; }

        void setClusteredLightingEnabled(bool value) { _clusteredLightingEnabled = value; }

        void setAreaLightsEnabled(bool value) { _areaLightsEnabled = value; }
        /// Area light shapes the cluster loop shades as area lights (bit 1 rect, 2 disk, 3 sphere).
        void setClusterAreaLightShapes(uint32_t mask) { _clusterAreaLightShapes = mask; }

        // SSAO in lighting mode (SSAOTYPE_LIGHTING): the material samples the SSAO texture.
        void setSsaoEnabled(bool value) { _ssaoEnabled = value; }
        // The device has a contact shadow mask for this pass (VT_FEATURE_CONTACT_SHADOWS).
        void setContactShadowsEnabled(bool value) { _contactShadowsEnabled = value; }
        // The device has this frame's Hi-Z pyramid of the drawing camera (VT_FEATURE_SSR_HIZ).
        void setSsrHiZEnabled(bool value) { _ssrHiZEnabled = value; }
        // The layer has decals in its cluster grid (VT_FEATURE_CLUSTER_DECALS).
        void setClusterDecalsEnabled(bool value) { _clusterDecalsEnabled = value; }
        bool clusterDecalsEnabled() const { return _clusterDecalsEnabled; }

        void setAtmosphereEnabled(bool value) { _atmosphereEnabled = value; }
        /// The sky reads the Hillaire atmosphere's tables (VT_FEATURE_ATMOSPHERE_LUT).
        void setAtmosphereLutEnabled(const bool value) { _atmosphereLutEnabled = value; }
        /// Fogged materials take the drawing camera's aerial perspective (VT_FEATURE_AERIAL_PERSPECTIVE).
        void setAerialPerspectiveEnabled(const bool value) { _aerialPerspectiveEnabled = value; }

        // The scene has SH light probes: they replace the flat ambient diffuse.
        void setLightProbesEnabled(bool value) { _lightProbesEnabled = value; }

        // Off without a scene atlas: an unbound texture reports nonzero size on Apple GPUs.
        void setEnvAtlasEnabled(bool value) { _envAtlasEnabled = value; }
        /// The scene atlas (and skybox) decode, as the binders' envParams.z.
        void setEnvAtlasEncoding(const EnvAtlasEncoding value) { _envAtlasEncoding = value; }
        /// AgX tone mapping, a variant so no other camera's forward tail carries it.
        void setToneMapAgxEnabled(const bool value) { _toneMapAgxEnabled = value; }
        /// FOG_DYNAMIC_SKY_HAZE, a variant so no other camera's tail carries the sky model.
        void setSkyHazeEnabled(const bool value) { _skyHazeEnabled = value; }
        /// Set around RenderPassOit's accumulation: forwardFragmentOit, additive blending.
        void setOitAccumulate(const bool value) { _oitAccumulate = value; }
        /// A probe volume bake's geometry capture: surfaces write what they are, not colour.
        void setProbeGBufferPass(const bool value) { _probeGBufferPass = value; }
        bool probeGBufferPass() const { return _probeGBufferPass; }
        bool oitAccumulate() const { return _oitAccumulate; }
        // Colour attachments of the forward target (1-4): one fragment output each.
        void setColorOutputCount(const int count) { _colorOutputCount = std::clamp(count, 1, 4); }

        /// A skybox and no atlas: materials reflect the skybox cube itself (no gloss prefilter).
        void setSkyboxReflectionEnabled(bool value) { _skyboxReflectionEnabled = value; }

        // Local reflection probe (box-projected cubemap) active this frame.
        void setReflectionProbeEnabled(bool value) { _reflectionProbeEnabled = value; }

    private:
        struct ShaderVariantOptions
        {
            bool skybox = false;
            // A sky that writes depth keeps its real depth (forwardSkyVertex).
            bool skyDepth = false;
            bool transparentPass = false;
            bool alphaTest = false;
            bool doubleSided = false;

            bool baseColorMap = false;
            // Linear (float) base colour map: no decode.
            bool baseColorMapLinear = false;
            bool normalMap = false;
            // TextureEncoding::SwizzleGGGR: x in alpha, y in green.
            bool normalMapPacked = false;
            // An environment atlas of the material's own, box-projected when boxProjection is set.
            bool materialEnvAtlas = false;
            bool boxProjection = false;
            bool metallicRoughnessMap = false;
            bool occlusionMap = false;
            bool emissiveMap = false;
            // Linear (float) emissive map: no decode.
            bool emissiveMapLinear = false;
            // Variants, so a material without these maps carries no read of them.
            bool glossMap = false;
            bool opacityMap = false;
            bool envAtlas = true;
            bool envAtlasRgbp = false;   // the scene atlas's encoding; neither is sRGB
            bool envAtlasRgbm = false;
            bool skyboxReflection = false;
            bool toneMapAgx = false;     // the camera tone-maps with AgX (setToneMapAgxEnabled)
            bool skyHaze = false;        // the camera's fog is a dynamic sky's haze (setSkyHazeEnabled)
            bool planarReflectionMap = false;   // reflections from the material's planar reflection map
            int colorOutputs = 1;        // fragment outputs, one per colour attachment (setColorOutputCount)
            bool dualSourceOutput = false;   // the material's blend state reads a second source colour
            bool oitAccumulate = false;      // an order-independent transparency accumulation (setOitAccumulate)

            bool shadowMapping = false;
            bool fog = false;
            bool parallax = false;
            bool clearcoat = false;
            bool anisotropy = false;
            bool anisotropyMap = false;
            bool iridescenceMap = false;          // the intensity map scales the iridescence
            bool iridescenceThicknessMap = false; // the thickness map blends min .. max
            bool diffuseTransmission = false;     // part of the diffuse light passes through
            bool diffuseTransmissionMap = false;  // the map scales the transmitted fraction
            bool diffuseTransmissionColorMap = false; // the map tints the transmitted light
            bool opacityKeepsSpecular = false;   // the specular's luminance adds to the opacity
            bool specularColorMap = false;       // the metalness specular colour map
            bool specularityFactorMap = false;   // the specularity factor map
            bool sheen = false;
            bool iridescence = false;
            bool transmission = false;
            bool dynamicRefraction = false;  // grab-pass refraction (StandardMaterial::useDynamicRefraction)
            bool ssr = false;                // screen-space reflections (StandardMaterial::useScreenSpaceReflection)
            bool opacityDither = false;      // Bayer8 dithered transparency in the opaque pass
            // Shadow-pass opacity dither, separate from opacityDither; decides whether the
            // shadow shader has a fragment stage on Vulkan.
            bool shadowDither = false;
            bool lightClustering = false;
            bool ssao = false;
            bool contactShadows = false;
            bool ssrHiZ = false;
            bool receiveDecals = true;
            bool clusterDecals = false;
            bool lightProbes = false;
            bool probeVolume = false;
            bool probeVolumeDebug = false;
            bool probeGBuffer = false;
            bool probeLighting = false;
            bool lightmap = false;      // Baked lightmap sampled at UV1, added to indirect diffuse
            bool vertexColors = false;
            bool skinning = false;
            bool morphing = false;
            bool specGloss = false;
            bool noSpecular = false;         // useSpecular false: no direct, area, clustered or reflected specular
            bool ggxSpecular = false;        // GGX direct specular instead of the default normalised Blinn-Phong
            bool orenNayar = false;
            bool detailNormals = false;
            bool displacement = false;
            bool atmosphere = false;
            bool atmosphereLut = false;      // the sky from the Hillaire tables (setAtmosphereLutEnabled)
            bool aerialPerspective = false;  // a fogged surface through the camera's aerial volume
            bool pointSpotAttenuation = false;
            bool multiLight = false;
            bool shadowCatcher = false;
            bool skyCubemap = false;
            bool reflectionProbe = false;  // Box-projected cubemap reflection probe
            bool surfaceLIC = false;    // Surface LIC flow visualization (velocity output + LIC compositing)
            bool instancing = false;    // Hardware instancing — per-instance transform from vertex slot 5
            bool instancingColor = false;  // 80-byte instance stride: per-instance base color overrides the material
            bool planarReflection = false;  // Planar reflection — screen-space UV sampling + Fresnel blend
            bool planarReflectionDepthPass = false;  // Depth pass: output distance-from-plane instead of PBR
            bool screenSpace = false;       // the world position IS the clip position (screen-space UI)
            bool clipPlanesMesh = false;    // the mesh instance's clipping planes discard fragments
            bool clipPlanesCamera = false;  // the camera's clipping planes discard fragments
            bool lodFade = false;           // the visibility range's dithered crossfade discards fragments
            bool motionVectors = false;     // the motion-vector program: every draw binds a motion palette
            bool lodFadeInstanced = false;  // the same per instance, decided in the instanced vertex stage
            bool lightmapBake = false;      // UV-space lightmap bake: rasterize the unwrap, output diffuse light
            bool lightmapBakeAccum = false; // Accumulating bake pass: direct light only, ambient already baked
            bool debugPass = false;         // Debug surface-quantity output (mode chosen at runtime)
            bool localShadows = false;      // Local light (spot/point) shadow mapping — 2D depth textures
            bool omniShadows = false;       // Omni light cubemap shadow mapping — depthcube textures
            bool cookie2D = false;          // Spot light cookie — 2D texture projected through the beam
            bool cookieCube = false;        // Omni light cookie — cubemap sampled by light→fragment direction
            bool vsmShadows = false;        // Directional EVSM_16F: moments texture sampled via Chebyshev.
            bool pcssShadows = false;       // Directional PCSS: raw depth samples, Vogel-disk blocker search.
            bool pcf1Shadows = false;       // Directional PCF1_32F: one comparison tap.
            bool pcf5Shadows = false;       // Directional PCF5_32F: 9-tap 5x5 kernel.
            bool dynamicBatch = false;      // Dynamic batching — per-vertex bone index + matrix palette
            bool pointSize = false;         // Point primitive rendering — [[point_size]] in vertex output
            bool areaLights = false;        // Area rectangular lights — MRP evaluation in main loop
            uint32_t clusterAreaShapes = 0; // the shapes the cluster loop shades as area lights
            bool unlit = false;             // KHR_materials_unlit, StandardMaterial::unlit — skip PBR lighting
            bool noLights = false;          // StandardMaterial::useLighting false: lit pipeline, no lights
            bool vertexColorGamma = false;  // vertex colours are gamma encoded: decode in the vertex stage
            bool pick = false;              // Picker id pass: write the packed id after the alpha test
            bool msdf = false;              // StandardMaterial::msdfMap: the base slot is a distance field
            bool noTonemap = false;         // StandardMaterial::useTonemap false: TONEMAP_NONE, no exposure
        };

        /// Exact identity of a compiled variant, compared in full; the hash only picks buckets.
        struct VariantKey
        {
            uint64_t programNameHash = 0;
            ShaderFeatureSet features;
            uint64_t chunksHash = 0;          // device-wide chunk registry overrides
            uint64_t materialChunksHash = 0;  // per-material chunk overrides

            bool operator==(const VariantKey&) const = default;

            [[nodiscard]] uint64_t hash() const
            {
                // The feature set folds in through its own hash, so the result is stable as it widens.
                uint64_t value = features.hash();
                for (const uint64_t part : {programNameHash, chunksHash, materialChunksHash}) {
                    value = fnv1aMix(value, part);
                }
                return value;
            }
        };

        struct VariantKeyHash
        {
            size_t operator()(const VariantKey& key) const
            {
                return static_cast<size_t>(key.hash());
            }
        };

        ShaderVariantOptions buildForwardVariantOptions(const Material* material, bool transparentPass,
                                                         bool dynamicBatch = false, bool skinning = false,
                                                         bool morphing = false, bool instancing = false,
                                                         bool instancingColor = false,
                                                         bool instanceLightmap = false,
                                                         bool screenSpace = false, uint32_t clipPlanes = 0) const;
        // buildForwardVariantOptions' sources, in the order it applies them.
        void applyStandardMaterialOptions(ShaderVariantOptions& options, const StandardMaterial& stdMat) const;
        /// A non-StandardMaterial: its parameters, then its shaderVariantKey bits.
        static void applyGenericMaterialOptions(ShaderVariantOptions& options, const Material* material,
            uint64_t variantBits);
        /// The variant-key bits every material honours.
        static void applyVariantKeyOptions(ShaderVariantOptions& options, uint64_t variantBits);
        static void applyDrawOptions(ShaderVariantOptions& options, uint64_t variantBits, bool dynamicBatch,
            bool skinning, bool morphing, bool instancing, bool instancingColor, bool instanceLightmap);
        /// The frame-wide switches the renderer sets before the draw loop.
        void applyFrameOptions(ShaderVariantOptions& options, uint64_t variantBits) const;
        static std::string resolveProgramName(const ShaderVariantOptions& options);
        static ShaderFeatureSet makeFeatureSet(const ShaderVariantOptions& options);
        VariantKey makeVariantKey(const std::string& programName, const ShaderVariantOptions& options, const Material* material) const;
        /// The variant from the Slang program `forward` or `shadow`; a chunk override compiles
        /// the program at run time.
        std::shared_ptr<Shader> buildForwardShaderVariant(const std::string& programName,
            const ShaderVariantOptions& options, uint64_t variantId, const SlangFileOverrides& overrides);
        /// buildForwardShaderVariant's definition and code, without creating the shader.
        bool forwardVariantCode(const std::string& programName, const ShaderVariantOptions& options,
            uint64_t variantId, const SlangFileOverrides& overrides, ShaderDefinition& definition, ShaderCode& code);
        /// For reloadChangedPrograms (watcher only).
        void rememberVariantRecipe(const VariantKey& key, const std::shared_ptr<Shader>& shader,
            const std::string& programName, const ShaderVariantOptions& options, uint64_t variantId,
            SlangFileOverrides overrides);
        /// In the priority Vulkan's pipeline applies to its family of modules.
        static const char* forwardVertexEntry(const ShaderVariantOptions& options);
        /// The depth-style variant of `programName` ("shadow" or "motion") for one draw.
        std::shared_ptr<Shader> depthStyleShader(const char* programName, const Material* material,
            bool dynamicBatch, bool skinning, bool morphing, bool instancing, bool instancingColor, bool vsm,
            uint32_t clipPlanes);
        /// Loaded once per override set; null with the error logged when unavailable.
        const SlangProgramBuild* slangProgram(const std::string& program, const SlangFileOverrides& overrides);
        /// The registry's overrides with the material's on top, as chunk files, sorted.
        SlangFileOverrides chunkOverrides(const Material* material) const;

        friend struct ProgramLibraryTestAccess;

        std::shared_ptr<Shader> resolveForwardShader(const Material* material, bool transparentPass,
            bool dynamicBatch, bool skinning, bool morphing, bool instancing, bool instancingColor,
            bool instanceLightmap, bool screenSpace, uint32_t clipPlanes);
        /// Every non-material input: draw flags low, forwardFrameBits() above. A switch missing
        /// from forwardFrameBits changes no variant (the Debug check in getForwardShader catches it).
        uint64_t forwardStateBits(bool transparentPass, bool dynamicBatch, bool skinning, bool morphing,
            bool instancing, bool instancingColor, bool instanceLightmap, bool screenSpace, uint32_t clipPlanes) const;

        std::shared_ptr<GraphicsDevice> _device;
        // Process-wide and never reused, so a memo of a dead library never matches.
        uint64_t _serial;
        uint64_t _forwardVariantsCreated = 0;
        std::array<bool, 2> _depthOnlyPrepared{};
        std::array<uint64_t, 2> _depthOnlyPreparedChunks{};
        std::unordered_map<VariantKey, std::shared_ptr<Shader>, VariantKeyHash> _forwardShaderCache;
        std::unordered_map<std::string, std::shared_ptr<SlangProgramBuild>> _slangPrograms;
        /// The builds requestSlangPrograms started, until slangProgram takes them over.
        std::unordered_map<std::string, std::shared_future<std::shared_ptr<SlangProgramBuild>>> _pendingSlangPrograms;
        /// The threads those compile on, made with the first request; joined first on destruction.
        std::unique_ptr<PipelineCompileQueue> _programQueue;
        static std::string slangProgramKey(const std::string& program, const SlangFileOverrides& overrides);
        /// Asks for `program` under `overrides` on the compile threads; true when it started one.
        bool requestSlangProgram(const std::string& program, const SlangFileOverrides& overrides);
        /// True when skipping is on and `program` under `overrides` is still compiling.
        bool skipsCompilingProgram(const std::string& program, const SlangFileOverrides& overrides);
        bool _skipCompilingPrograms = false;
        int _skippedVariants = 0;
        uint64_t _deferredVariants = 0;
        /// What each build was compiled from, and its sources' fingerprint (watcher only).
        struct SlangProgramSources
        {
            std::string program;
            SlangFileOverrides overrides;
            uint64_t fingerprint = 0;
        };
        std::unordered_map<std::string, SlangProgramSources> _slangProgramSources;
        /// How each cached variant was built (watcher only), so it can be rebuilt in place.
        struct VariantRecipe
        {
            std::string programName;
            ShaderVariantOptions options;
            uint64_t variantId = 0;
            SlangFileOverrides overrides;
        };
        std::unordered_map<VariantKey, VariantRecipe, VariantKeyHash> _variantRecipes;
        bool _skyCubemapAvailable = false;
        bool _planarReflectionDepthPass = false;
        bool _lightmapBakePass = false;
        bool _lightmapBakeAccumulate = false;
        bool _debugPassEnabled = false;
        bool _localShadowsEnabled = false;
        bool _omniShadowsEnabled = false;
        bool _cookie2DEnabled = false;
        bool _cookieCubeEnabled = false;
        bool _vsmShadowsEnabled = false;
        bool _pcssShadowsEnabled = false;
        bool _pcf1ShadowsEnabled = false;
        bool _pcf5ShadowsEnabled = false;

        ShaderChunks _chunks;
        uint64_t _cachedChunksHash = 0;
        bool _clusteredLightingEnabled = false;
        bool _areaLightsEnabled = false;
        uint32_t _clusterAreaLightShapes = 0xEu;
        bool _ssaoEnabled = false;
        bool _contactShadowsEnabled = false;
        bool _ssrHiZEnabled = false;
        bool _clusterDecalsEnabled = false;
        bool _atmosphereEnabled = false;
        bool _atmosphereLutEnabled = false;
        bool _aerialPerspectiveEnabled = false;
        bool _lightProbesEnabled = false;
        bool _envAtlasEnabled = true;
        bool _skyboxReflectionEnabled = false;
        bool _toneMapAgxEnabled = false;
        bool _skyHazeEnabled = false;
        bool _oitAccumulate = false;
        bool _probeGBufferPass = false;
        int _colorOutputCount = 1;
        EnvAtlasEncoding _envAtlasEncoding = EnvAtlasEncoding::Srgb;
        bool _reflectionProbeEnabled = false;
    };

    void setProgramLibrary(const std::shared_ptr<GraphicsDevice>& device, const std::shared_ptr<ProgramLibrary>& library);
    std::shared_ptr<ProgramLibrary> getProgramLibrary(const std::shared_ptr<GraphicsDevice>& device);
    /// Forgets the device's library, freeing it and its shaders. The library holds its device,
    /// so the engine that set it calls this as it is destroyed.
    void releaseProgramLibrary(GraphicsDevice* device);
}

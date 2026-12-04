// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 23.07.2026
//
// The shader feature list, resolved by ProgramLibrary and read as `vtFeatureMaskN` constants
// (Metal function / Vulkan specialization constants). Adding a feature is one line here: indices
// follow declaration order, the words widen every 32 features, generate_shader_bindings.py emits
// the Slang side, and nothing persists an index, so the list may be reordered.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include "core/hash.h"

#define VT_SHADER_FEATURES(X) \
    X(BaseColorMap,              "VT_FEATURE_BASE_COLOR_MAP") \
    X(BaseColorMapLinear,        "VT_FEATURE_BASE_COLOR_MAP_LINEAR") \
    X(EmissiveMapLinear,         "VT_FEATURE_EMISSIVE_MAP_LINEAR") \
    X(SkyboxReflection,          "VT_FEATURE_SKYBOX_REFLECTION") \
    X(NormalMap,                 "VT_FEATURE_NORMAL_MAP") \
    X(NormalMapPacked,           "VT_FEATURE_NORMAL_MAP_PACKED") \
    X(MaterialEnvAtlas,          "VT_FEATURE_MATERIAL_ENV_ATLAS") \
    X(BoxProjection,             "VT_FEATURE_BOX_PROJECTION") \
    X(MetallicRoughnessMap,      "VT_FEATURE_METAL_ROUGHNESS_MAP") \
    X(OcclusionMap,              "VT_FEATURE_OCCLUSION_MAP") \
    X(EmissiveMap,               "VT_FEATURE_EMISSIVE_MAP") \
    X(AlphaTest,                 "VT_FEATURE_ALPHA_TEST") \
    X(DoubleSided,               "VT_FEATURE_DOUBLE_SIDED") \
    X(Shadows,                   "VT_FEATURE_SHADOWS") \
    X(Fog,                       "VT_FEATURE_FOG") \
    X(VertexColors,              "VT_FEATURE_VERTEX_COLORS") \
    X(PointSpotAttenuation,      "VT_FEATURE_POINT_SPOT_ATTENUATION") \
    X(MultiLight,                "VT_FEATURE_MULTI_LIGHT") \
    X(EnvAtlas,                  "VT_FEATURE_ENV_ATLAS") \
    X(Parallax,                  "VT_FEATURE_PARALLAX") \
    X(Clearcoat,                 "VT_FEATURE_CLEARCOAT") \
    X(Anisotropy,                "VT_FEATURE_ANISOTROPY") \
    X(AnisotropyMap,             "VT_FEATURE_ANISOTROPY_MAP") \
    X(OpacityKeepsSpecular,      "VT_FEATURE_OPACITY_KEEPS_SPECULAR") \
    X(SpecularColorMap,          "VT_FEATURE_SPECULAR_COLOR_MAP") \
    X(SpecularityFactorMap,      "VT_FEATURE_SPECULARITY_FACTOR_MAP") \
    X(Sheen,                     "VT_FEATURE_SHEEN") \
    X(Iridescence,               "VT_FEATURE_IRIDESCENCE") \
    X(Transmission,              "VT_FEATURE_TRANSMISSION") \
    X(LightClustering,           "VT_FEATURE_LIGHT_CLUSTERING") \
    X(Ssao,                      "VT_FEATURE_SSAO") \
    X(LightProbes,               "VT_FEATURE_LIGHT_PROBES") \
    X(Skinning,                  "VT_FEATURE_SKINNING") \
    X(Morphing,                  "VT_FEATURE_MORPHS") \
    X(SpecGloss,                 "VT_FEATURE_SPEC_GLOSS") \
    X(NoSpecular,                "VT_FEATURE_NO_SPECULAR") \
    X(GgxSpecular,               "VT_FEATURE_GGX_SPECULAR") \
    X(OrenNayar,                 "VT_FEATURE_OREN_NAYAR") \
    X(DetailNormals,             "VT_FEATURE_DETAIL_NORMALS") \
    X(Displacement,              "VT_FEATURE_DISPLACEMENT") \
    X(Atmosphere,                "VT_FEATURE_ATMOSPHERE") \
    X(AtmosphereLut,             "VT_FEATURE_ATMOSPHERE_LUT") \
    X(AerialPerspective,         "VT_FEATURE_AERIAL_PERSPECTIVE") \
    X(ShadowCatcher,             "VT_FEATURE_SHADOW_CATCHER") \
    X(SkyCubemap,                "VT_FEATURE_SKY_CUBEMAP") \
    X(Instancing,                "VT_FEATURE_INSTANCING") \
    X(PlanarReflection,          "VT_FEATURE_PLANAR_REFLECTION") \
    X(PlanarReflectionDepthPass, "VT_FEATURE_PLANAR_REFLECTION_DEPTH_PASS") \
    X(LocalShadows,              "VT_FEATURE_LOCAL_SHADOWS") \
    X(OmniShadows,               "VT_FEATURE_OMNI_SHADOWS") \
    X(DynamicBatch,              "VT_FEATURE_DYNAMIC_BATCH") \
    X(PointSize,                 "VT_FEATURE_POINT_SIZE") \
    X(Unlit,                     "VT_FEATURE_UNLIT") \
    X(Pick,                      "VT_FEATURE_PICK") \
    X(AreaLights,                "VT_FEATURE_AREA_LIGHTS") \
    X(ClusterAreaRect,           "VT_FEATURE_CLUSTER_AREA_RECT") \
    X(ClusterAreaDisk,           "VT_FEATURE_CLUSTER_AREA_DISK") \
    X(ClusterAreaSphere,         "VT_FEATURE_CLUSTER_AREA_SPHERE") \
    X(VsmShadows,                "VT_FEATURE_VSM_SHADOWS") \
    X(Lightmap,                  "VT_FEATURE_LIGHTMAP") \
    X(DynamicRefraction,         "VT_FEATURE_DYNAMIC_REFRACTION") \
    X(OpacityDither,             "VT_FEATURE_OPACITY_DITHER") \
    X(ShadowDither,              "VT_FEATURE_SHADOW_DITHER") \
    X(PcssShadows,               "VT_FEATURE_PCSS_SHADOWS") \
    X(Pcf1Shadows,               "VT_FEATURE_PCF1_SHADOWS") \
    X(Pcf5Shadows,               "VT_FEATURE_PCF5_SHADOWS") \
    X(ReflectionProbe,           "VT_FEATURE_REFLECTION_PROBE") \
    X(Ssr,                       "VT_FEATURE_SSR") \
    X(SurfaceLic,                "VT_FEATURE_SURFACE_LIC") \
    X(DebugPass,                 "VT_FEATURE_DEBUG_PASS") \
    X(InstancingColor,           "VT_FEATURE_INSTANCING_COLOR") \
    X(LightmapBake,              "VT_FEATURE_LIGHTMAP_BAKE") \
    X(LightmapBakeAccum,         "VT_FEATURE_LIGHTMAP_BAKE_ACCUM") \
    X(Cookie2D,                  "VT_FEATURE_COOKIE_2D") \
    X(CookieCube,                "VT_FEATURE_COOKIE_CUBE") \
    X(Skybox,                    "VT_FEATURE_SKYBOX") \
    X(SkyDepth,                  "VT_FEATURE_SKY_DEPTH") \
    X(TransparentPass,           "VT_FEATURE_TRANSPARENT_PASS") \
    X(ScreenSpace,               "VT_FEATURE_SCREEN_SPACE") \
    X(Msdf,                      "VT_FEATURE_MSDF") \
    X(NoTonemap,                 "VT_FEATURE_NO_TONEMAP") \
    X(NoLights,                  "VT_FEATURE_NO_LIGHTS") \
    X(VertexColorGamma,          "VT_FEATURE_VERTEX_COLOR_GAMMA") \
    X(GlossMap,                  "VT_FEATURE_GLOSS_MAP") \
    X(OpacityMap,                "VT_FEATURE_OPACITY_MAP") \
    X(EnvAtlasRgbp,              "VT_FEATURE_ENV_ATLAS_RGBP") \
    X(EnvAtlasRgbm,              "VT_FEATURE_ENV_ATLAS_RGBM") \
    X(ToneMapAgx,                "VT_FEATURE_TONEMAP_AGX") \
    X(DualSourceOutput,          "VT_FEATURE_DUAL_SOURCE_OUTPUT") \
    X(ColorOutputs2,             "VT_FEATURE_COLOR_OUTPUTS_2") \
    X(ColorOutputs3,             "VT_FEATURE_COLOR_OUTPUTS_3") \
    X(ColorOutputs4,             "VT_FEATURE_COLOR_OUTPUTS_4") \
    X(ClipPlanesMesh,            "VT_FEATURE_CLIP_PLANES_MESH") \
    X(ClipPlanesCamera,          "VT_FEATURE_CLIP_PLANES_CAMERA") \
    X(LodFade,                   "VT_FEATURE_LOD_FADE") \
    X(LodFadeInstanced,          "VT_FEATURE_LOD_FADE_INSTANCED") \
    X(IridescenceMap,            "VT_FEATURE_IRIDESCENCE_MAP") \
    X(IridescenceThicknessMap,   "VT_FEATURE_IRIDESCENCE_THICKNESS_MAP") \
    X(DiffuseTransmission,       "VT_FEATURE_DIFFUSE_TRANSMISSION") \
    X(DiffuseTransmissionMap,    "VT_FEATURE_DIFFUSE_TRANSMISSION_MAP") \
    X(DiffuseTransmissionColorMap, "VT_FEATURE_DIFFUSE_TRANSMISSION_COLOR_MAP") \
    X(SkyHaze,                   "VT_FEATURE_SKY_HAZE") \
    X(PlanarReflectionMap,       "VT_FEATURE_PLANAR_REFLECTION_MAP") \
    X(OitAccumulate,             "VT_FEATURE_OIT_ACCUMULATE") \
    X(ProbeVolume,               "VT_FEATURE_PROBE_VOLUME") \
    X(ProbeVolumeDebug,          "VT_FEATURE_PROBE_VOLUME_DEBUG") \
    X(ProbeGBuffer,              "VT_FEATURE_PROBE_GBUFFER") \
    X(ProbeLighting,             "VT_FEATURE_PROBE_LIGHTING") \
    X(MotionVectors,             "VT_FEATURE_MOTION_VECTORS") \
    X(ContactShadows,            "VT_FEATURE_CONTACT_SHADOWS") \
    X(SsrHiZ,                    "VT_FEATURE_SSR_HIZ") \
    X(ClusterDecals,             "VT_FEATURE_CLUSTER_DECALS")

namespace visutwin::canvas
{
    /// A dense INDEX (not a bit mask), from declaration order.
    enum class ShaderFeature : uint32_t
    {
#define VT_DECLARE_SHADER_FEATURE(symbol, defineName) symbol,
        VT_SHADER_FEATURES(VT_DECLARE_SHADER_FEATURE)
#undef VT_DECLARE_SHADER_FEATURE
        Count
    };

    inline constexpr size_t kShaderFeatureCount =
        static_cast<size_t>(ShaderFeature::Count);

    /// 32-bit words holding every feature; also the Vulkan specialization constant count.
    inline constexpr size_t kShaderFeatureWordCount =
        (kShaderFeatureCount + 31u) / 32u;

    /**
     * The features of one shader variant. Caches key it by hash() and full equality.
     */
    class ShaderFeatureSet
    {
    public:
        constexpr ShaderFeatureSet() = default;

        constexpr ShaderFeatureSet& set(const ShaderFeature feature, const bool enabled = true)
        {
            const auto index = static_cast<uint32_t>(feature);
            const uint32_t bit = 1u << (index & 31u);
            if (enabled) {
                _words[index >> 5u] |= bit;
            } else {
                _words[index >> 5u] &= ~bit;
            }
            return *this;
        }

        [[nodiscard]] constexpr bool test(const ShaderFeature feature) const
        {
            const auto index = static_cast<uint32_t>(feature);
            return (_words[index >> 5u] & (1u << (index & 31u))) != 0u;
        }

        /// True when every listed feature is present.
        [[nodiscard]] constexpr bool testAll(const std::initializer_list<ShaderFeature> features) const
        {
            for (const auto feature : features) {
                if (!test(feature)) return false;
            }
            return true;
        }

        /// A whole word at once. A program other than forward and shadow (compose) may give a
        /// word's bits its own meaning.
        constexpr ShaderFeatureSet& setWord(const size_t index, const uint32_t value)
        {
            _words[index] = value;
            return *this;
        }

        [[nodiscard]] constexpr uint32_t word(const size_t index) const { return _words[index]; }
        [[nodiscard]] constexpr const std::array<uint32_t, kShaderFeatureWordCount>& words() const { return _words; }

        constexpr bool operator==(const ShaderFeatureSet&) const = default;

        /// FNV-1a over the words, for names and hash containers; caches compare full sets, so a
        /// collision cannot select the wrong variant.
        [[nodiscard]] constexpr uint64_t hash() const
        {
            uint64_t value = kFnv1aOffsetBasis;
            for (const uint32_t w : _words) {
                value = fnv1aBytesOf(value, w, 4);
            }
            return value;
        }

    private:
        std::array<uint32_t, kShaderFeatureWordCount> _words{};
    };
}

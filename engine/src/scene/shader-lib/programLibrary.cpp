// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.10.2025
//
#include "programLibrary.h"

#include "platform/graphics/blendState.h"

#include "shaderChunks.h"

#include <assert.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#include "core/hash.h"
#include "platform/graphics/slangCompiler.h"
#include "platform/graphics/deviceCache.h"
#include "scene/materials/materialParameterRead.h"
#include "scene/renderer/cullModeResolve.h"
#include "spdlog/spdlog.h"
#include "scene/materials/material.h"

namespace visutwin::canvas
{
    namespace
    {
        DeviceCache programLibraryDeviceCache;
        std::unordered_map<GraphicsDevice*, std::shared_ptr<ProgramLibrary>> programLibraries;
        
        bool hasTextureParameter(const Material* material, std::initializer_list<const char*> names)
        {
            if (const auto* value = findMaterialParameter(material, names)) {
                if (const auto* texture = std::get_if<Texture*>(value)) {
                    return *texture != nullptr;
                }
            }
            return false;
        }
    }

    namespace
    {
        uint64_t nextProgramLibrarySerial()
        {
            static uint64_t serial = 0;
            return ++serial;
        }
    }

    ProgramLibrary::ProgramLibrary(const std::shared_ptr<GraphicsDevice>& device)
        : _device(device),
          _serial(nextProgramLibrarySerial())
    {
    }

    void setProgramLibrary(const std::shared_ptr<GraphicsDevice>& device, const std::shared_ptr<ProgramLibrary>& library)
    {
        assert(library != nullptr && "ProgramLibrary cannot be null");
        programLibraries[device.get()] = library;
        programLibraryDeviceCache.get<ProgramLibrary>(device, [library] {
            return library;
        });
    }

    std::shared_ptr<ProgramLibrary> getProgramLibrary(const std::shared_ptr<GraphicsDevice>& device)
    {
        const auto it = programLibraries.find(device.get());
        return it != programLibraries.end() ? it->second : nullptr;
    }

    void releaseProgramLibrary(GraphicsDevice* device)
    {
        // Out of both maps first, freed after: a shader's destructor must not find it half-removed.
        std::shared_ptr<ProgramLibrary> released;
        if (const auto it = programLibraries.find(device); it != programLibraries.end()) {
            released = std::move(it->second);
            programLibraries.erase(it);
        }
        programLibraryDeviceCache.remove(device);
        released.reset();
    }

    namespace
    {
        bool variantBit(const uint64_t variantBits, const int bit)
        {
            return (variantBits & (1ull << bit)) != 0ull;
        }
    }

    // Sources in order: the material, the variant-key bits, the draw, the frame switches.
    ProgramLibrary::ShaderVariantOptions ProgramLibrary::buildForwardVariantOptions(const Material* material,
        const bool transparentPass, const bool dynamicBatch, const bool skinning, const bool morphing,
        const bool instancing, const bool instancingColor, const bool instanceLightmap, const bool screenSpace,
        const uint32_t clipPlanes) const
    {
        ShaderVariantOptions options{};
        options.transparentPass = transparentPass;
        options.screenSpace = screenSpace;
        options.clipPlanesMesh = (clipPlanes & CLIP_PLANES_MESH) != 0;
        // The camera's planes do not clip screen-space elements.
        options.clipPlanesCamera = (clipPlanes & CLIP_PLANES_CAMERA) != 0 && !screenSpace;
        options.lodFade = (clipPlanes & CLIP_LOD_FADE) != 0;
        options.lodFadeInstanced = (clipPlanes & CLIP_LOD_FADE_INSTANCED) != 0;
        options.skybox = material && material->isSkybox();
        options.skyDepth = options.skybox && material->depthState() && material->depthState()->depthWrite();
        options.alphaTest = material && material->alphaMode() == AlphaMode::MASK;
        options.pick = material && material->pickPass();

        const uint64_t variantBits = material ? material->shaderVariantKey() : 0ull;
        if (const auto* stdMat = dynamic_cast<const StandardMaterial*>(material)) {
            applyStandardMaterialOptions(options, *stdMat);
        } else {
            applyGenericMaterialOptions(options, material, variantBits);
        }
        applyVariantKeyOptions(options, variantBits);
        applyDrawOptions(options, variantBits, dynamicBatch, skinning, morphing, instancing, instancingColor,
            instanceLightmap);
        applyFrameOptions(options, variantBits);
        // A blend reading a second source colour needs a fragment that writes one.
        options.dualSourceOutput = material && material->blendState() &&
            material->blendState()->usesDualSourceBlending() && _device && _device->supportsDualSourceBlending();
        // The scene's reflection probe replaces only the specular of materials that ask for it.
        options.reflectionProbe = options.reflectionProbe && material && material->useReflectionProbe();
        options.probeVolume = material && material->probeVolume() && !options.skybox;
        options.probeVolumeDebug = options.probeVolume && material->probeVolumeDebug();
        options.probeLighting = material && material->probeVolumeLighting();
        options.probeGBuffer = _probeGBufferPass && !options.skybox;
        return options;
    }

    void ProgramLibrary::applyStandardMaterialOptions(ShaderVariantOptions& options,
        const StandardMaterial& stdMat) const
    {
        // Only twoSidedLighting flips a back face's normal; CULLFACE_NONE alone does not.
        options.doubleSided = stdMat.twoSidedLighting();

        options.baseColorMap = (stdMat.diffuseMap() || stdMat.baseColorTexture());
        options.baseColorMapLinear = stdMat.diffuseMap() && isFloatPixelFormat(stdMat.diffuseMap()->format());
        options.normalMap = (stdMat.normalMap() || stdMat.normalTexture());
        options.normalMapPacked = stdMat.normalMap() &&
            stdMat.normalMap()->encoding() == TextureEncoding::SwizzleGGGR;
        options.materialEnvAtlas = stdMat.envAtlas() != nullptr;
        options.boxProjection = stdMat.cubeMapProjection() == CUBEPROJ_BOX;
        options.metallicRoughnessMap = (stdMat.metalnessMap() || stdMat.metallicRoughnessTexture());
        options.occlusionMap = (stdMat.aoMap() || stdMat.occlusionTexture());
        options.emissiveMap = (stdMat.emissiveMap() || stdMat.emissiveTexture());
        options.emissiveMapLinear = stdMat.emissiveMap() && isFloatPixelFormat(stdMat.emissiveMap()->format());
        options.glossMap = stdMat.glossMap() != nullptr;
        options.opacityMap = stdMat.opacityMap() != nullptr;

        options.fog = stdMat.useFog() && !options.skybox;
        options.skyHaze = options.fog && _skyHazeEnabled;
        options.planarReflectionMap = stdMat.planarReflectionMap() != nullptr && !options.skybox;
        options.parallax = stdMat.heightMap() != nullptr;
        options.clearcoat = stdMat.clearCoat() > 0.0f;
        // Blinn-Phong unless the material asks for GGX; anisotropy needs it too.
        options.ggxSpecular = stdMat.enableGGXSpecular();
        options.anisotropy = options.ggxSpecular && stdMat.anisotropy() != 0.0f;
        options.anisotropyMap = options.anisotropy && stdMat.anisotropyMap() != nullptr;
        // The specular maps tint the metalness workflow's non-metal F0 only.
        options.specularColorMap = stdMat.useMetalness() && stdMat.useMetalnessSpecularColor() &&
            stdMat.specularColorMap() != nullptr;
        options.specularityFactorMap = stdMat.useMetalness() && stdMat.specularityFactorMap() != nullptr;
        // A kept specular adds to the opacity only under normal or premultiplied blending.
        if (!stdMat.opacityFadesSpecular()) {
            const auto& blend = stdMat.blendState();
            options.opacityKeepsSpecular = blend && blend->enabled() &&
                blend->colorDstFactor() == BLENDMODE_ONE_MINUS_SRC_ALPHA;
        }
        options.sheen = stdMat.sheenRoughness() > 0.0f || stdMat.sheenColor() != Color(0.0f, 0.0f, 0.0f, 1.0f);
        options.iridescence = stdMat.iridescenceIntensity() > 0.0f;
        options.iridescenceMap = options.iridescence && stdMat.iridescenceMap() != nullptr;
        options.iridescenceThicknessMap = options.iridescence && stdMat.iridescenceThicknessMap() != nullptr;
        options.diffuseTransmission = stdMat.diffuseTransmission() > 0.0f;
        options.diffuseTransmissionMap = options.diffuseTransmission && stdMat.diffuseTransmissionMap() != nullptr;
        options.diffuseTransmissionColorMap = options.diffuseTransmission &&
            stdMat.diffuseTransmissionColorMap() != nullptr;
        options.transmission = stdMat.transmissionFactor() > 0.0f;
        options.dynamicRefraction = options.transmission && stdMat.useDynamicRefraction();
        options.ssr = stdMat.useScreenSpaceReflection();
        options.receiveDecals = stdMat.receiveDecals();
        options.opacityDither = stdMat.opacityDither();
        options.lightmap = stdMat.lightMap() != nullptr;
        // Vertex colours are otherwise an opt-in (variant bit 21), but asking for
        // emissiveVertexColor is that opt-in.
        options.vertexColors = stdMat.emissiveVertexColor();
        options.vertexColorGamma = stdMat.vertexColorGamma();
        // The specular workflow runs through the spec-gloss variant.
        options.specGloss = stdMat.usesSpecularWorkflow() || stdMat.specGlossMap() != nullptr;
        options.noSpecular = !stdMat.rendersSpecular();
        options.orenNayar = stdMat.useOrenNayar();
        options.detailNormals = stdMat.detailNormalMap() != nullptr;
        options.displacement = stdMat.displacementMap() != nullptr;
        // Drops only the lights (applyFrameOptions drops the clustered ones).
        options.noLights = !stdMat.useLighting();
        options.msdf = stdMat.msdfMap() != nullptr;
        // An MSDF map is read as a distance field only on the unlit path.
        options.unlit = stdMat.unlit() || options.msdf;
        options.noTonemap = !stdMat.useTonemap();
        options.shadowCatcher = stdMat.shadowCatcher();
        // DEVIATION: a material property; upstream does planar reflection in a script.
        options.planarReflection = stdMat.reflectionMap() != nullptr;

    }

    void ProgramLibrary::applyGenericMaterialOptions(ShaderVariantOptions& options, const Material* material,
        const uint64_t variantBits)
    {
        options.doubleSided = resolveMaterialCullMode(material) == CullMode::CULLFACE_NONE;

        options.baseColorMap = (material && material->hasBaseColorTexture()) ||
            hasTextureParameter(material, {"texture_baseColorMap", "texture_diffuseMap", "baseColorTexture"});
        options.normalMap = (material && material->hasNormalTexture()) ||
            hasTextureParameter(material, {"texture_normalMap", "normalTexture"});
        options.metallicRoughnessMap = (material && material->hasMetallicRoughnessTexture()) ||
            hasTextureParameter(material, {"texture_metallicRoughnessMap", "metallicRoughnessTexture"});
        options.occlusionMap = (material && material->hasOcclusionTexture()) ||
            hasTextureParameter(material, {"texture_occlusionMap", "occlusionTexture"});
        options.emissiveMap = (material && material->hasEmissiveTexture()) ||
            hasTextureParameter(material, {"texture_emissiveMap", "emissiveTexture"});

        bool skyboxOverride = options.skybox;
        if (readParameterBool(findMaterialParameter(material, {"material_isSkybox", "isSkybox"}), skyboxOverride)) {
            options.skybox = skyboxOverride;
        }

        // A generic material takes from its shaderVariantKey what StandardMaterial reads from
        // typed properties.
        options.fog = !options.skybox || variantBit(variantBits, 11);
        options.parallax = variantBit(variantBits, 12);
        options.clearcoat = variantBit(variantBits, 13);
        options.anisotropy = variantBit(variantBits, 14);
        options.sheen = variantBit(variantBits, 15);
        options.iridescence = variantBit(variantBits, 16);
        options.transmission = variantBit(variantBits, 17);
        options.specGloss = variantBit(variantBits, 24);
        options.orenNayar = variantBit(variantBits, 25);
        options.detailNormals = variantBit(variantBits, 26);
        options.displacement = variantBit(variantBits, 27);
        options.lightmap = variantBit(variantBits, 34);
    }

    void ProgramLibrary::applyVariantKeyOptions(ShaderVariantOptions& options, const uint64_t variantBits)
    {
        // Bits every material honours, StandardMaterial included.
        options.shadowMapping = !options.skybox || variantBit(variantBits, 10);
        options.vertexColors = options.vertexColors || variantBit(variantBits, 21);
        options.pointSpotAttenuation = !options.skybox || variantBit(variantBits, 29);
        options.multiLight = !options.skybox || variantBit(variantBits, 30);
        options.pointSize = variantBit(variantBits, 31);
        // unlit: bit 32 (KHR_materials_unlit).
        options.unlit = options.unlit || variantBit(variantBits, 32);
        // Gamma-encoded vertex colours: bit 35.
        options.vertexColorGamma = options.vertexColorGamma || variantBit(variantBits, 35);
        // GGX direct specular: bit 36.
        options.ggxSpecular = options.ggxSpecular || variantBit(variantBits, 36);
    }

    void ProgramLibrary::applyDrawOptions(ShaderVariantOptions& options, const uint64_t variantBits,
        const bool dynamicBatch, const bool skinning, const bool morphing, const bool instancing,
        const bool instancingColor, const bool instanceLightmap)
    {
        options.lightmap = options.lightmap || instanceLightmap;
        // The variant-key bits stay a material-level override of the per-draw flags.
        options.skinning = skinning || variantBit(variantBits, 22);
        options.morphing = morphing || variantBit(variantBits, 23);
        // Instancing follows the draw. A material opting in by bit 33 is assumed to use the
        // 80-byte layout with a per-instance colour.
        const bool materialInstancing = variantBit(variantBits, 33);
        options.instancing = instancing || materialInstancing;
        options.instancingColor = instancing ? instancingColor : materialInstancing;
        options.dynamicBatch = dynamicBatch;
    }

    void ProgramLibrary::applyFrameOptions(ShaderVariantOptions& options, const uint64_t variantBits) const
    {
        options.envAtlas = _envAtlasEnabled;
        options.envAtlasRgbp = _envAtlasEncoding == EnvAtlasEncoding::Rgbp;
        options.envAtlasRgbm = _envAtlasEncoding == EnvAtlasEncoding::Rgbm;
        options.skyboxReflection = _skyboxReflectionEnabled;
        options.toneMapAgx = _toneMapAgxEnabled;
        options.colorOutputs = _colorOutputCount;
        options.oitAccumulate = _oitAccumulate;
        options.reflectionProbe = _reflectionProbeEnabled;
        options.lightClustering = _clusteredLightingEnabled || variantBit(variantBits, 18);
        options.ssao = _ssaoEnabled || variantBit(variantBits, 19);
        // The mask holds opaque surfaces: a blended surface would read the shadow behind it.
        options.contactShadows = _contactShadowsEnabled && !options.transparentPass;
        options.ssrHiZ = _ssrHiZEnabled;
        options.clusterDecals = _clusterDecalsEnabled && options.receiveDecals;
        options.lightProbes = _lightProbesEnabled || variantBit(variantBits, 20);
        options.atmosphere = (_atmosphereEnabled && options.skybox) || variantBit(variantBits, 28);
        options.atmosphereLut = options.atmosphere && _atmosphereLutEnabled;
        options.aerialPerspective = _aerialPerspectiveEnabled && options.fog && !options.skybox && !options.unlit;

        if (options.skybox && _skyCubemapAvailable) {
            options.skyCubemap = true;
        }

        options.planarReflectionDepthPass = _planarReflectionDepthPass;
        options.lightmapBake = _lightmapBakePass;
        options.lightmapBakeAccum = _lightmapBakeAccumulate;
        // A bake never samples a previous lightmap, or each re-bake feeds on the one before.
        if (options.lightmapBake) {
            options.lightmap = false;
        }

        options.debugPass = _debugPassEnabled;

        // The skybox never takes the light switches.
        options.localShadows = _localShadowsEnabled && !options.skybox;
        options.omniShadows = _omniShadowsEnabled && !options.skybox;
        options.cookie2D = _cookie2DEnabled && !options.skybox;
        options.cookieCube = _cookieCubeEnabled && !options.skybox;
        options.vsmShadows = _vsmShadowsEnabled && !options.skybox;
        options.pcssShadows = _pcssShadowsEnabled;
        options.pcf1Shadows = _pcf1ShadowsEnabled && !options.skybox;
        options.pcf5Shadows = _pcf5ShadowsEnabled && !options.skybox;
        options.areaLights = _areaLightsEnabled && !options.skybox;
        options.clusterAreaShapes = _clusterAreaLightShapes;

        if (options.noLights) {
            options.lightClustering = false;
            options.areaLights = false;
            options.localShadows = false;
            options.omniShadows = false;
            options.cookie2D = false;
            options.cookieCube = false;
        }
    }

    std::string ProgramLibrary::resolveProgramName(const ShaderVariantOptions& options)
    {
        return options.skybox ? "skybox" : "forward";
    }

    ShaderFeatureSet ProgramLibrary::makeFeatureSet(
        const ShaderVariantOptions& options)
    {
        ShaderFeatureSet features;
        const auto set = [&features](const ShaderFeature feature, const bool enabled) {
            if (enabled) features.set(feature);
        };
        set(ShaderFeature::TransparentPass, options.transparentPass);
        set(ShaderFeature::Skybox, options.skybox);
        set(ShaderFeature::SkyDepth, options.skyDepth);
        set(ShaderFeature::BaseColorMap, options.baseColorMap);
        set(ShaderFeature::BaseColorMapLinear, options.baseColorMap && options.baseColorMapLinear);
        set(ShaderFeature::NormalMap, options.normalMap);
        set(ShaderFeature::NormalMapPacked, options.normalMap && options.normalMapPacked);
        set(ShaderFeature::MaterialEnvAtlas, options.materialEnvAtlas);
        set(ShaderFeature::BoxProjection, options.boxProjection);
        set(ShaderFeature::MetallicRoughnessMap, options.metallicRoughnessMap);
        set(ShaderFeature::OcclusionMap, options.occlusionMap);
        set(ShaderFeature::EmissiveMap, options.emissiveMap);
        set(ShaderFeature::EmissiveMapLinear, options.emissiveMap && options.emissiveMapLinear);
        set(ShaderFeature::GlossMap, options.glossMap);
        set(ShaderFeature::OpacityMap, options.opacityMap);
        set(ShaderFeature::AlphaTest, options.alphaTest);
        set(ShaderFeature::DoubleSided, options.doubleSided);
        set(ShaderFeature::Shadows, options.shadowMapping);
        set(ShaderFeature::Fog, options.fog);
        set(ShaderFeature::VertexColors, options.vertexColors);
        set(ShaderFeature::PointSpotAttenuation, options.pointSpotAttenuation);
        set(ShaderFeature::MultiLight, options.multiLight);
        set(ShaderFeature::EnvAtlas, options.envAtlas);
        set(ShaderFeature::EnvAtlasRgbp, options.envAtlasRgbp);
        set(ShaderFeature::EnvAtlasRgbm, options.envAtlasRgbm);
        set(ShaderFeature::SkyboxReflection, options.skyboxReflection);
        set(ShaderFeature::ToneMapAgx, options.toneMapAgx);
        set(ShaderFeature::SkyHaze, options.skyHaze);
        set(ShaderFeature::PlanarReflectionMap, options.planarReflectionMap);
        set(ShaderFeature::DualSourceOutput, options.dualSourceOutput);
        set(ShaderFeature::ColorOutputs2, options.colorOutputs == 2);
        set(ShaderFeature::ColorOutputs3, options.colorOutputs == 3);
        set(ShaderFeature::ColorOutputs4, options.colorOutputs == 4);
        set(ShaderFeature::OitAccumulate, options.oitAccumulate);
        set(ShaderFeature::Parallax, options.parallax);
        set(ShaderFeature::Clearcoat, options.clearcoat);
        set(ShaderFeature::Anisotropy, options.anisotropy);
        set(ShaderFeature::AnisotropyMap, options.anisotropyMap);
        set(ShaderFeature::OpacityKeepsSpecular, options.opacityKeepsSpecular);
        set(ShaderFeature::SpecularColorMap, options.specularColorMap);
        set(ShaderFeature::SpecularityFactorMap, options.specularityFactorMap);
        set(ShaderFeature::Sheen, options.sheen);
        set(ShaderFeature::Iridescence, options.iridescence);
        set(ShaderFeature::IridescenceMap, options.iridescenceMap);
        set(ShaderFeature::IridescenceThicknessMap, options.iridescenceThicknessMap);
        set(ShaderFeature::DiffuseTransmission, options.diffuseTransmission);
        set(ShaderFeature::DiffuseTransmissionMap, options.diffuseTransmissionMap);
        set(ShaderFeature::DiffuseTransmissionColorMap, options.diffuseTransmissionColorMap);
        set(ShaderFeature::Transmission, options.transmission);
        set(ShaderFeature::LightClustering, options.lightClustering);
        set(ShaderFeature::Ssao, options.ssao);
        set(ShaderFeature::ContactShadows, options.contactShadows);
        set(ShaderFeature::SsrHiZ, options.ssrHiZ && options.ssr);
        set(ShaderFeature::ClusterDecals, options.clusterDecals);
        set(ShaderFeature::LightProbes, options.lightProbes);
        set(ShaderFeature::ProbeVolume, options.probeVolume);
        set(ShaderFeature::ProbeVolumeDebug, options.probeVolumeDebug);
        set(ShaderFeature::ProbeGBuffer, options.probeGBuffer);
        set(ShaderFeature::ProbeLighting, options.probeLighting);
        set(ShaderFeature::Skinning, options.skinning);
        set(ShaderFeature::Morphing, options.morphing);
        set(ShaderFeature::SpecGloss, options.specGloss);
        set(ShaderFeature::NoSpecular, options.noSpecular);
        set(ShaderFeature::GgxSpecular, options.ggxSpecular);
        set(ShaderFeature::OrenNayar, options.orenNayar);
        set(ShaderFeature::DetailNormals, options.detailNormals);
        set(ShaderFeature::Displacement, options.displacement);
        set(ShaderFeature::Atmosphere, options.atmosphere);
        set(ShaderFeature::AtmosphereLut, options.atmosphereLut);
        set(ShaderFeature::AerialPerspective, options.aerialPerspective);
        set(ShaderFeature::ShadowCatcher, options.shadowCatcher);
        set(ShaderFeature::SkyCubemap, options.skyCubemap);
        set(ShaderFeature::Instancing, options.instancing);
        set(ShaderFeature::InstancingColor, options.instancingColor);
        set(ShaderFeature::PlanarReflection, options.planarReflection);
        set(ShaderFeature::PlanarReflectionDepthPass,
            options.planarReflectionDepthPass);
        set(ShaderFeature::ScreenSpace, options.screenSpace);
        set(ShaderFeature::ClipPlanesMesh, options.clipPlanesMesh);
        set(ShaderFeature::ClipPlanesCamera, options.clipPlanesCamera);
        set(ShaderFeature::LodFade, options.lodFade);
        set(ShaderFeature::LodFadeInstanced, options.lodFadeInstanced);
        set(ShaderFeature::MotionVectors, options.motionVectors);
        set(ShaderFeature::Msdf, options.msdf);
        set(ShaderFeature::NoTonemap, options.noTonemap);
        set(ShaderFeature::LightmapBake, options.lightmapBake);
        set(ShaderFeature::LightmapBakeAccum, options.lightmapBakeAccum);
        set(ShaderFeature::DebugPass, options.debugPass);
        set(ShaderFeature::LocalShadows, options.localShadows);
        set(ShaderFeature::OmniShadows, options.omniShadows);
        set(ShaderFeature::Cookie2D, options.cookie2D);
        set(ShaderFeature::CookieCube, options.cookieCube);
        set(ShaderFeature::DynamicBatch, options.dynamicBatch);
        set(ShaderFeature::PointSize, options.pointSize);
        set(ShaderFeature::Unlit, options.unlit);
        set(ShaderFeature::NoLights, options.noLights);
        set(ShaderFeature::VertexColorGamma, options.vertexColorGamma);
        set(ShaderFeature::Pick, options.pick);
        set(ShaderFeature::AreaLights, options.areaLights);
        // Left clear unless both are on, so a variant does not split on a setting it never reads.
        const bool clusterAreas = options.areaLights && options.lightClustering;
        set(ShaderFeature::ClusterAreaRect, clusterAreas && (options.clusterAreaShapes & (1u << 1)) != 0);
        set(ShaderFeature::ClusterAreaDisk, clusterAreas && (options.clusterAreaShapes & (1u << 2)) != 0);
        set(ShaderFeature::ClusterAreaSphere, clusterAreas && (options.clusterAreaShapes & (1u << 3)) != 0);
        set(ShaderFeature::VsmShadows, options.vsmShadows);
        set(ShaderFeature::Lightmap, options.lightmap);
        set(ShaderFeature::DynamicRefraction, options.dynamicRefraction);
        set(ShaderFeature::OpacityDither, options.opacityDither);
        set(ShaderFeature::ShadowDither, options.shadowDither);
        set(ShaderFeature::PcssShadows, options.pcssShadows);
        set(ShaderFeature::Pcf1Shadows, options.pcf1Shadows);
        set(ShaderFeature::Pcf5Shadows, options.pcf5Shadows);
        set(ShaderFeature::ReflectionProbe, options.reflectionProbe);
        set(ShaderFeature::Ssr, options.ssr);
        set(ShaderFeature::SurfaceLic, options.surfaceLIC);
        return features;
    }

    ProgramLibrary::VariantKey ProgramLibrary::makeVariantKey(const std::string& programName,
        const ShaderVariantOptions& options, const Material* material) const
    {
        // Built from the resolved options only, never the raw shaderVariantKey (which would
        // split identical variants). The key holds the feature set itself, compared exactly.
        VariantKey key;
        key.programNameHash = fnv1a64(programName);
        key.features = makeFeatureSet(options);

        // Chunk overrides change the source without a feature: their hashes key the variant.
        key.chunksHash = _chunks.hash();
        if (material) {
            key.materialChunksHash = material->shaderChunksHash();
        }
        return key;
    }

    namespace
    {
        const std::vector<uint32_t>* entrySpirv(const SlangProgramBuild& build, const std::string_view name)
        {
            for (const auto& entry : build.entries) {
                if (entry.name == name) {
                    return &entry.spirv;
                }
            }
            return nullptr;
        }
    }

    ProgramLibrary::~ProgramLibrary()
    {
        // The compile threads finish first: their jobs read the device this library holds.
        _programQueue.reset();
    }

    namespace
    {
        /// "skybox" is the forward program under another name.
        const char* slangProgramOf(const std::string& programName)
        {
            return programName == "shadow" ? "shadow" : programName == "motion" ? "motion" : "forward";
        }
    }

    std::string ProgramLibrary::slangProgramKey(const std::string& program, const SlangFileOverrides& overrides)
    {
        uint64_t fingerprint = fnv1a64(program);
        for (const auto& [name, source] : overrides) {
            fingerprint = fnv1a64(source, fnv1a64(name, fingerprint));
        }
        return program + ":" + std::to_string(fingerprint);
    }

    bool ProgramLibrary::requestSlangProgram(const std::string& program, const SlangFileOverrides& overrides)
    {
        const std::string key = slangProgramKey(program, overrides);
        if (_slangPrograms.contains(key) || _pendingSlangPrograms.contains(key)) {
            return false;
        }
        // The watcher's fingerprint is taken before the compile, as slangProgram does.
        if (slangShaderWatchEnabled()) {
            _slangProgramSources[key] = {program, overrides, slangSourceFingerprint(program, {}, overrides)};
        }
        auto promise = std::make_shared<std::promise<std::shared_ptr<SlangProgramBuild>>>();
        _pendingSlangPrograms[key] = promise->get_future().share();
        if (!_programQueue) {
            _programQueue = std::make_unique<PipelineCompileQueue>();
        }
        // SlangCompiler gives each concurrent compile a global session of its own.
        _programQueue->submit([device = _device.get(), program, overrides, promise] {
            auto build = std::make_shared<SlangProgramBuild>();
            if (!loadSlangProgram(device, program, {}, overrides, *build)) {
                build.reset();
            }
            promise->set_value(std::move(build));
        });
        return true;
    }

    int ProgramLibrary::requestSlangPrograms(const Material* material, const bool shadowCaster)
    {
        const bool runtime = slangRuntimeCompileWanted();
        int started = 0;
        if (const SlangFileOverrides overrides = chunkOverrides(material); !overrides.empty() || runtime) {
            started += requestSlangProgram("forward", overrides) ? 1 : 0;
        }
        // A caster takes its material's overrides only under shadowNeedsMaterial; the shared
        // material-less shadow variants take the registry's alone.
        if (shadowCaster) {
            const SlangFileOverrides shadowOverrides = chunkOverrides(shadowNeedsMaterial(material) ? material : nullptr);
            if (!shadowOverrides.empty() || runtime) {
                started += requestSlangProgram("shadow", shadowOverrides) ? 1 : 0;
            }
        }
        return started;
    }

    bool ProgramLibrary::skipsCompilingProgram(const std::string& program, const SlangFileOverrides& overrides)
    {
        // A draw that may wait has a program the bundle lacks compiled off the frame instead.
        if (!_skipCompilingPrograms && _device && _device->programsMayDefer() &&
            (!overrides.empty() || slangRuntimeCompileWanted())) {
            const std::string key = slangProgramKey(program, overrides);
            if (_slangPrograms.contains(key)) {
                return false;
            }
            requestSlangProgram(program, overrides);
            const auto pending = _pendingSlangPrograms.find(key);
            if (pending == _pendingSlangPrograms.end() ||
                pending->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                return false;
            }
            ++_deferredVariants;
            return true;
        }
        if (!_skipCompilingPrograms || _pendingSlangPrograms.empty()) {
            return false;
        }
        const auto pending = _pendingSlangPrograms.find(slangProgramKey(program, overrides));
        if (pending == _pendingSlangPrograms.end() ||
            pending->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            return false;   // not requested, or built: slangProgram takes it over
        }
        ++_skippedVariants;
        return true;
    }

    const SlangProgramBuild* ProgramLibrary::slangProgram(const std::string& program, const SlangFileOverrides& overrides)
    {
        const std::string key = slangProgramKey(program, overrides);
        if (const auto found = _slangPrograms.find(key); found != _slangPrograms.end()) {
            return found->second.get();
        }
        // Compiling on a compile thread (requestSlangPrograms): take it over once it is done.
        if (const auto pending = _pendingSlangPrograms.find(key); pending != _pendingSlangPrograms.end()) {
            std::shared_ptr<SlangProgramBuild> build = pending->second.get();
            _pendingSlangPrograms.erase(pending);
            _slangPrograms[key] = build;
            return build.get();
        }
        // Taken BEFORE the compile, so an edit landing during it is reloaded on the next poll.
        if (slangShaderWatchEnabled()) {
            _slangProgramSources[key] = {program, overrides, slangSourceFingerprint(program, {}, overrides)};
        }
        auto build = std::make_shared<SlangProgramBuild>();
        if (!loadSlangProgram(_device.get(), program, {}, overrides, *build)) {
            build.reset();
        }
        _slangPrograms[key] = build;
        return build.get();
    }

    const char* ProgramLibrary::forwardVertexEntry(const ShaderVariantOptions& options)
    {
        if (options.dynamicBatch) {
            return "forwardDynamicBatchVertex";
        }
        if (options.skinning) {
            return options.morphing ? "forwardSkinnedMorphedVertex" : "forwardSkinnedVertex";
        }
        if (options.morphing) {
            return "forwardMorphedVertex";
        }
        if (options.skybox) {
            return "forwardSkyVertex";
        }
        if (options.instancing) {
            return options.instancingColor ? "forwardInstancedColorVertex" : "forwardInstancedVertex";
        }
        if (options.pointSize && options.vertexColors) {
            return "forwardPointVertex";
        }
        if (options.vertexColors) {
            return "forwardColorVertex";
        }
        return "forwardVertex";
    }

    SlangFileOverrides ProgramLibrary::chunkOverrides(const Material* material) const
    {
        // The registry's overrides, then the material's on top; sorted so the fingerprint does
        // not depend on map order.
        std::unordered_map<std::string, std::string> merged = _chunks.overrides();
        if (material) {
            for (const auto& [name, source] : material->shaderChunkOverrides()) {
                merged[name] = source;
            }
        }
        SlangFileOverrides overrides;
        overrides.reserve(merged.size());
        for (const auto& [name, source] : merged) {
            overrides.emplace_back(name + ".slang", source);
        }
        std::sort(overrides.begin(), overrides.end());
        return overrides;
    }

    std::shared_ptr<Shader> ProgramLibrary::buildForwardShaderVariant(const std::string& programName,
        const ShaderVariantOptions& options, const uint64_t variantId, const SlangFileOverrides& overrides)
    {
        ShaderDefinition definition;
        ShaderCode code;
        if (!forwardVariantCode(programName, options, variantId, overrides, definition, code)) {
            return nullptr;
        }
        return _device->createShaderFromCode(definition, code);
    }

    bool ProgramLibrary::forwardVariantCode(const std::string& programName, const ShaderVariantOptions& options,
        const uint64_t variantId, const SlangFileOverrides& overrides, ShaderDefinition& definition, ShaderCode& code)
    {
        const bool shadow = programName == "shadow";
        const bool motion = programName == "motion";
        const SlangProgramBuild* build = slangProgram(slangProgramOf(programName), overrides);
        if (!build) {
            return false;
        }

        definition.name = "program-" + programName;
        definition.name += options.transparentPass ? "-transparent" : "-opaque";
        definition.name += "-" + std::to_string(variantId);
        definition.features = makeFeatureSet(options);
        definition.vshader = forwardVertexEntry(options);
        // Vulkan runs no shadow fragment stage for a caster that needs neither VSM moments nor
        // the opacity frontend; Metal keeps the frontend.
        const bool metal = _device->shaderLanguage() == ShaderLanguage::Msl;
        const bool needsOpacity = options.alphaTest || options.shadowDither || options.clipPlanesMesh ||
            options.clipPlanesCamera || options.lodFade || options.lodFadeInstanced;
        if (motion) {
            definition.fshader = "motionFragment";
        } else if (shadow) {
            definition.fshader = options.vsmShadows ? "shadowVsmFragment"
                : (needsOpacity || metal) ? "shadowOpacityFragment" : "";
        } else {
            static constexpr const char* kMultipleTargetEntries[] = {"forwardFragmentMrt2",
                "forwardFragmentMrt3", "forwardFragmentMrt4"};
            definition.fshader = options.oitAccumulate ? "forwardFragmentOit"
                : options.dualSourceOutput ? "forwardFragmentDualSource"
                : options.colorOutputs > 1 ? kMultipleTargetEntries[options.colorOutputs - 2] : "forwardFragment";
        }

        // The shadow program is specialised too: Metal refuses a function reading function
        // constants unspecialised.
        code.specializeFeatures = true;
        code.depthOnlyFragment = shadow && !options.vsmShadows;
        if (metal) {
            code.metalLibrary = build->metalLibrary;
            code.metalSource = build->metalSource;
        } else {
            const auto* vertex = entrySpirv(*build, "forwardVertex");
            if (!vertex) {
                spdlog::error("ProgramLibrary: the Slang program '{}' has no forwardVertex entry", programName);
                return false;
            }
            code.vertexSpirv = *vertex;
            if (!definition.fshader.empty()) {
                const auto* fragment = entrySpirv(*build, definition.fshader);
                if (!fragment) {
                    spdlog::error("ProgramLibrary: the Slang program '{}' has no {} entry", programName,
                        definition.fshader);
                    return false;
                }
                code.fragmentSpirv = *fragment;
            }
            for (const auto& entry : build->entries) {
                if (entry.stage == "vertex" && entry.name != "forwardVertex") {
                    code.vertexFamily.push_back({entry.name, entry.spirv});
                }
            }
        }
        return true;
    }

    namespace
    {
        constexpr unsigned kForwardDrawBitCount = 12;
    }

    uint64_t ProgramLibrary::forwardFrameBits() const
    {
        uint64_t bits = 0;
        unsigned index = 0;
        const auto add = [&bits, &index](const bool value) {
            bits |= static_cast<uint64_t>(value) << index++;
        };
        // Every switch applyFrameOptions reads.
        add(_envAtlasEnabled);
        add(_reflectionProbeEnabled);
        add(_clusteredLightingEnabled);
        add(_ssaoEnabled);
        add(_contactShadowsEnabled);
        add(_ssrHiZEnabled);
        add(_clusterDecalsEnabled);
        add(_lightProbesEnabled);
        add(_atmosphereEnabled);
        add(_atmosphereLutEnabled);
        add(_aerialPerspectiveEnabled);
        add(_skyCubemapAvailable);
        add(_planarReflectionDepthPass);
        add(_lightmapBakePass);
        add(_lightmapBakeAccumulate);
        add(_debugPassEnabled);
        add(_localShadowsEnabled);
        add(_omniShadowsEnabled);
        add(_cookie2DEnabled);
        add(_cookieCubeEnabled);
        add(_vsmShadowsEnabled);
        add(_pcssShadowsEnabled);
        add(_pcf1ShadowsEnabled);
        add(_pcf5ShadowsEnabled);
        add(_areaLightsEnabled);
        add((_clusterAreaLightShapes & (1u << 1)) != 0);
        add((_clusterAreaLightShapes & (1u << 2)) != 0);
        add((_clusterAreaLightShapes & (1u << 3)) != 0);
        add(_envAtlasEncoding == EnvAtlasEncoding::Rgbp);
        add(_envAtlasEncoding == EnvAtlasEncoding::Rgbm);
        add(_skyboxReflectionEnabled);
        add(_toneMapAgxEnabled);
        add(_skyHazeEnabled);
        add(_oitAccumulate);
        add(_probeGBufferPass);
        add(((_colorOutputCount - 1) & 1) != 0);
        add(((_colorOutputCount - 1) & 2) != 0);
        return bits;
    }

    uint64_t ProgramLibrary::forwardStateBits(const bool transparentPass, const bool dynamicBatch,
        const bool skinning, const bool morphing, const bool instancing, const bool instancingColor,
        const bool instanceLightmap, const bool screenSpace, const uint32_t clipPlanes) const
    {
        uint64_t bits = 0;
        unsigned index = 0;
        const auto add = [&bits, &index](const bool value) {
            bits |= static_cast<uint64_t>(value) << index++;
        };
        add(transparentPass);
        add(dynamicBatch);
        add(skinning);
        add(morphing);
        add(instancing);
        add(instancingColor);
        add(instanceLightmap);
        add(screenSpace);
        add((clipPlanes & CLIP_PLANES_MESH) != 0);
        add((clipPlanes & CLIP_PLANES_CAMERA) != 0);
        add((clipPlanes & CLIP_LOD_FADE) != 0);
        add((clipPlanes & CLIP_LOD_FADE_INSTANCED) != 0);
        static_assert(kForwardDrawBitCount == 12, "one bit per draw flag above");
        return bits | (forwardFrameBits() << kForwardDrawBitCount);
    }

    bool ProgramLibrary::forwardShaderResolved(const Material* material, const uint64_t frameBits) const
    {
        if (!material) {
            return false;
        }
        const uint64_t version = material->uniformsVersion();
        for (const auto& memo : material->forwardShaderMemo()) {
            if (memo.library == _serial && memo.materialVersion == version &&
                (memo.state >> kForwardDrawBitCount) == frameBits) {
                return true;
            }
        }
        return false;
    }

    std::shared_ptr<Shader> ProgramLibrary::getForwardShader(const Material* material, const bool transparentPass,
        const bool dynamicBatch, const bool skinning, const bool morphing,
        const bool instancing, const bool instancingColor, const bool instanceLightmap, const bool screenSpace,
        const uint32_t clipPlanes)
    {
        if (!_device) {
            return nullptr;
        }
        if (!material) {
            return resolveForwardShader(material, transparentPass, dynamicBatch, skinning, morphing,
                instancing, instancingColor, instanceLightmap, screenSpace, clipPlanes);
        }

        // A function of the material (version), the draw flags, the frame switches and the
        // chunk registry; unchanged, the material's memo answers.
        const uint64_t state = forwardStateBits(transparentPass, dynamicBatch, skinning, morphing,
            instancing, instancingColor, instanceLightmap, screenSpace, clipPlanes);
        const uint64_t version = material->uniformsVersion();
        const uint64_t chunksHash = _chunks.hash();
        for (const auto& memo : material->forwardShaderMemo()) {
            if (memo.library == _serial && memo.materialVersion == version && memo.state == state &&
                memo.chunksHash == chunksHash) {
                if (auto shader = memo.shader.lock()) {
#ifndef NDEBUG
                    // A disagreeing memo means an input missing from the key (a mutator that
                    // skipped markUniformsDirty(), or a switch missing from forwardStateBits).
                    const auto resolved = resolveForwardShader(material, transparentPass, dynamicBatch,
                        skinning, morphing, instancing, instancingColor, instanceLightmap, screenSpace, clipPlanes);
                    if (resolved != shader) {
                        spdlog::error("ProgramLibrary: the forward shader remembered for material '{}' is not "
                            "the one its state resolves to", material->name());
                        assert(resolved == shader && "stale forward shader memo");
                        return resolved;
                    }
#endif
                    return shader;
                }
            }
        }

        auto shader = resolveForwardShader(material, transparentPass, dynamicBatch, skinning, morphing,
            instancing, instancingColor, instanceLightmap, screenSpace, clipPlanes);
        if (shader) {
            auto& memo = material->nextForwardShaderMemo();
            memo.library = _serial;
            memo.materialVersion = version;
            memo.state = state;
            memo.chunksHash = chunksHash;
            memo.shader = shader;
        }
        return shader;
    }

    std::shared_ptr<Shader> ProgramLibrary::resolveForwardShader(const Material* material, const bool transparentPass,
        const bool dynamicBatch, const bool skinning, const bool morphing,
        const bool instancing, const bool instancingColor, const bool instanceLightmap, const bool screenSpace,
        const uint32_t clipPlanes)
    {
        const ShaderVariantOptions options = buildForwardVariantOptions(material, transparentPass, dynamicBatch,
            skinning, morphing, instancing, instancingColor, instanceLightmap, screenSpace, clipPlanes);
        const std::string programName = resolveProgramName(options);
        // A registry change purges the cached variants.
        if (_chunks.hash() != _cachedChunksHash) {
            _forwardShaderCache.clear();
            _variantRecipes.clear();
            _cachedChunksHash = _chunks.hash();
        }

        const VariantKey key = makeVariantKey(programName, options, material);

        const auto cached = _forwardShaderCache.find(key);
        if (cached != _forwardShaderCache.end()) {
            return cached->second;
        }

        auto overrides = chunkOverrides(material);
        if (skipsCompilingProgram(slangProgramOf(programName), overrides)) {
            return nullptr;
        }
        const uint64_t variantId = key.hash();
        ++_forwardVariantsCreated;
        auto shader = buildForwardShaderVariant(programName, options, variantId, overrides);
        if (!shader) {
            spdlog::error("Failed to build shader variant '{}' (id={:#x}, localShadows={}, shadows={}, envAtlas={})",
                programName, variantId, options.localShadows, options.shadowMapping, options.envAtlas);
        }
        _forwardShaderCache[key] = shader;
        rememberVariantRecipe(key, shader, programName, options, variantId, std::move(overrides));
        return shader;
    }

    void ProgramLibrary::rememberVariantRecipe(const VariantKey& key, const std::shared_ptr<Shader>& shader,
        const std::string& programName, const ShaderVariantOptions& options, const uint64_t variantId,
        SlangFileOverrides overrides)
    {
        if (shader && slangShaderWatchEnabled()) {
            _variantRecipes[key] = {programName, options, variantId, std::move(overrides)};
        }
    }

    int ProgramLibrary::reloadChangedPrograms()
    {
        if (!_device) {
            return 0;
        }
        // A failed compile keeps the previous build and fingerprint.
        std::vector<std::pair<std::string, SlangFileOverrides>> changed;
        for (auto& [key, sources] : _slangProgramSources) {
            const uint64_t fingerprint = slangSourceFingerprint(sources.program, {}, sources.overrides);
            if (fingerprint == 0 || fingerprint == sources.fingerprint) {
                continue;
            }
            SlangProgramBuild build;
            if (!loadSlangProgram(_device.get(), sources.program, {}, sources.overrides, build)) {
                spdlog::warn("Shader watcher: the program '{}' did not compile; its variants keep their code",
                    sources.program);
                continue;
            }
            auto& slot = _slangPrograms[key];
            if (slot) {
                *slot = std::move(build);
            } else {
                slot = std::make_shared<SlangProgramBuild>(std::move(build));
            }
            sources.fingerprint = fingerprint;
            changed.emplace_back(sources.program, sources.overrides);
        }
        if (changed.empty()) {
            return 0;
        }

        // Their variants take the new code in place, so every holder keeps its shader.
        int reloaded = 0;
        for (const auto& [key, recipe] : _variantRecipes) {
            const std::string program = slangProgramOf(recipe.programName);
            const bool rebuilt = std::any_of(changed.begin(), changed.end(), [&](const auto& entry) {
                return entry.first == program && entry.second == recipe.overrides;
            });
            const auto cached = _forwardShaderCache.find(key);
            if (!rebuilt || cached == _forwardShaderCache.end() || !cached->second) {
                continue;
            }
            ShaderDefinition definition;
            ShaderCode code;
            if (!forwardVariantCode(recipe.programName, recipe.options, recipe.variantId, recipe.overrides,
                    definition, code)) {
                continue;
            }
            if (definition.vshader != cached->second->vertexEntry() ||
                definition.fshader != cached->second->fragmentEntry()) {
                spdlog::warn("Shader watcher: variant '{}' changed its entry points; it keeps its previous code",
                    cached->second->name());
                continue;
            }
            if (_device->replaceShaderCode(*cached->second, code)) {
                ++reloaded;
            } else {
                spdlog::warn("Shader watcher: the device refused the recompiled variant '{}'", cached->second->name());
            }
        }
        spdlog::info("Shader watcher: reloaded {} variant(s) of {} program build(s)", reloaded, changed.size());
        return reloaded;
    }

    void ProgramLibrary::prepareDepthOnlyShaders(const bool vsm)
    {
        const size_t index = vsm ? 1 : 0;
        if (_depthOnlyPrepared[index] && _depthOnlyPreparedChunks[index] == _chunks.hash()) {
            return;
        }
        _depthOnlyPrepared[index] = true;
        _depthOnlyPreparedChunks[index] = _chunks.hash();
        (void)getShadowShader(nullptr, false, false, false, false, false, vsm);
        (void)getShadowShader(nullptr, true, false, false, false, false, vsm);
    }

    bool ProgramLibrary::shadowNeedsMaterial(const Material* material)
    {
        if (!material) {
            return false;
        }
        if (material->alphaMode() == AlphaMode::MASK) {
            return true;
        }
        const auto* stdMat = dynamic_cast<const StandardMaterial*>(material);
        return stdMat && stdMat->opacityShadowDitherMode() != DitherMode::DITHER_NONE;
    }

    std::shared_ptr<Shader> ProgramLibrary::getShadowShader(const Material* material,
        const bool dynamicBatch, const bool skinning,
        const bool morphing, const bool instancing, const bool instancingColor, const bool vsm,
        const uint32_t clipPlanes)
    {
        return depthStyleShader("shadow", material, dynamicBatch, skinning, morphing, instancing, instancingColor,
            vsm, clipPlanes);
    }

    std::shared_ptr<Shader> ProgramLibrary::getMotionShader(const Material* material,
        const bool dynamicBatch, const bool skinning,
        const bool morphing, const bool instancing, const bool instancingColor, const uint32_t clipPlanes)
    {
        return depthStyleShader("motion", material, dynamicBatch, skinning, morphing, instancing, instancingColor,
            false, clipPlanes);
    }

    std::shared_ptr<Shader> ProgramLibrary::depthStyleShader(const char* programName, const Material* material,
        const bool dynamicBatch, const bool skinning,
        const bool morphing, const bool instancing, const bool instancingColor, const bool vsm,
        const uint32_t clipPlanes)
    {
        if (!_device) {
            return nullptr;
        }
        const auto* stdMat = dynamic_cast<const StandardMaterial*>(material);

        ShaderVariantOptions options{};
        options.skybox = false;
        options.transparentPass = false;
        // A masked material must run its opacity frontend, or it shadows its whole quad.
        options.alphaTest = material && material->alphaMode() == AlphaMode::MASK;
        options.baseColorMap = options.alphaTest &&
            (stdMat ? (stdMat->diffuseMap() != nullptr || stdMat->baseColorTexture() != nullptr)
                    : (material && material->hasBaseColorTexture()));
        // A motion draw is tested against the scene depth: no shadow dither.
        const bool motion = std::string_view(programName) == "motion";
        options.motionVectors = motion;
        options.shadowDither = !motion && stdMat &&
            stdMat->opacityShadowDitherMode() != DitherMode::DITHER_NONE;
        options.doubleSided = false;
        options.shadowMapping = true;
        options.fog = false;
        options.multiLight = false;
        options.dynamicBatch = dynamicBatch;
        options.skinning = skinning;
        options.morphing = morphing;
        // Instanced casters transform per instance, as in the forward pass.
        options.instancing = instancing;
        options.instancingColor = instancing && instancingColor;
        // From the light being rendered, never the scene-wide VSM switch, which the forward
        // pass sets after the frame's shadow passes.
        options.vsmShadows = vsm;
        // Camera planes never clip a shadow, which renders from the light.
        options.clipPlanesMesh = (clipPlanes & CLIP_PLANES_MESH) != 0;
        options.clipPlanesCamera = (clipPlanes & CLIP_PLANES_CAMERA) != 0;
        options.lodFade = (clipPlanes & CLIP_LOD_FADE) != 0;
        options.lodFadeInstanced = (clipPlanes & CLIP_LOD_FADE_INSTANCED) != 0;

        const VariantKey key = makeVariantKey(programName, options, material);
        const auto cached = _forwardShaderCache.find(key);
        if (cached != _forwardShaderCache.end()) {
            return cached->second;
        }

        auto overrides = chunkOverrides(material);
        if (skipsCompilingProgram(programName, overrides)) {
            return nullptr;
        }
        auto shader = buildForwardShaderVariant(programName, options, key.hash(), overrides);
        _forwardShaderCache[key] = shader;
        rememberVariantRecipe(key, shader, programName, options, key.hash(), std::move(overrides));
        return shader;
    }

    void ProgramLibrary::bindMaterial(const std::shared_ptr<GraphicsDevice>& device, const Material* material,
        const bool transparentPass, const bool dynamicBatch, const bool skinning, const bool morphing,
        const bool instancing, const bool instancingColor, const bool instanceLightmap, const bool screenSpace,
        const uint32_t clipPlanes)
    {
        if (!device) {
            return;
        }

        auto shader = material ? material->shaderOverride() : nullptr;
        if (!shader) {
            shader = getForwardShader(material, transparentPass, dynamicBatch, skinning, morphing,
                instancing, instancingColor, instanceLightmap, screenSpace, clipPlanes);
        }

        auto blendState = material ? material->drawBlendState() : nullptr;
        auto depthState = material ? material->depthState() : nullptr;

        // A still-compiling variant clears the shader, so the draw neither requests nor binds
        // a pipeline of the previous one.
        if (shader || device->nullVariantSkipsDraw()) {
            device->setShader(shader);
        }
        if (blendState) {
            device->setBlendState(blendState);
        }
        if (depthState) {
            device->setDepthState(depthState);
            // Reset on every material, or a decal's bias leaks onto the next draw.
            device->setDepthBias(depthState->depthBias(), depthState->slopeDepthBias(), 0.0f);
        }
        device->setMaterial(material);
    }
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// The per-pass lighting block, one layout on every backend (Metal buffer 4, Vulkan set 2 binding
// 0), declared field for field by `LightingData` in forward-fragment-head.slang. Every member is a
// vec4 or four 4-byte scalars, so C++, std140 and Metal agree. Contract: AGENTS.md, lighting block.
//
#pragma once

#include <cstddef>
#include <cstdint>

#include "atmosphereLutBinding.h"
#include "probeVolumeBlock.h"
#include "texture.h"

namespace visutwin::canvas
{
    struct DerivedLighting;
    struct ShadowParams;
    struct Vector3;
    class Texture;

    /// One light of the main array.
    struct GpuLightBlock
    {
        float positionRange[4]  = {0.0f, 0.0f, 0.0f, 0.0f};   // xyz position, w range
        float directionType[4]  = {0.0f, -1.0f, 0.0f, 0.0f};  // xyz direction, w type (0 dir, 1 point, 2 spot)
        float colorIntensity[4] = {1.0f, 1.0f, 1.0f, 0.0f};   // rgb linear colour, w intensity
        // innerCos, outerCos, falloffLinear, shadow slot (-1 none; local 0/1 or directional slot)
        float coneParams[4]     = {1.0f, 1.0f, 1.0f, -1.0f};
        // Area source half axes: xyz width axis, w the LightShape; xyz height axis, w 1 + the
        // contact shadow mask channel of a directional light (0: none).
        float areaRightHalfWidth[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float areaUpHalfHeight[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        // x hasCookie, y slot in the light type's pool, z CookieChannel, w cookieFalloff (spot).
        float cookieFlags[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    };

    /// Env-atlas encoding tag stored in LightingBlock::envParams[2].
    enum class EnvAtlasEncoding : uint32_t
    {
        Srgb = 0u,
        Rgbp = 1u,
        Rgbm = 2u,
    };

    /// The scene atlas's encoding, which the uniform and the variant both take from here.
    inline EnvAtlasEncoding envAtlasEncodingOf(const Texture* atlas)
    {
        if (!atlas) {
            return EnvAtlasEncoding::Srgb;
        }
        switch (atlas->encoding()) {
        case TextureEncoding::RGBP:
            return EnvAtlasEncoding::Rgbp;
        case TextureEncoding::RGBM:
            return EnvAtlasEncoding::Rgbm;
        default:
            return EnvAtlasEncoding::Srgb;
        }
    }

    /// The atlas's encoding, or the skybox's without one: one variant decodes both, so an RGBP
    /// skybox read as sRGB would draw dark.
    inline EnvAtlasEncoding sceneEnvEncodingOf(const Texture* atlas, const Texture* skybox)
    {
        return envAtlasEncodingOf(atlas ? atlas : skybox);
    }

    struct LightingBlock
    {
        float ambient[4]            = {0.0f, 0.0f, 0.0f, 0.0f};  // rgb ambient
        float cameraPosExposure[4]  = {0.0f, 0.0f, 0.0f, 1.0f};  // xyz camera, w exposure
        uint32_t lightCount[4]      = {0u, 0u, 0u, 0u};          // x = active light count
        GpuLightBlock lights[8];
        float fogColorDensity[4]    = {0.0f, 0.0f, 0.0f, 0.0f};  // rgb fog color, w density
        float fogStartEndType[4]    = {10.0f, 100.0f, 0.0f, 0.0f}; // start, end, type(0/1/2), pad
        // x=skyboxIntensity, y=hasEnvAtlas(0/1), z=EnvAtlasEncoding, w=skyboxMip
        float envParams[4]          = {1.0f, 0.0f, 0.0f, 0.0f};

        // Directional shadow slot 0: four column-major cascade matrices, world -> atlas UV + depth.
        float shadowMatrices[64]       = {};
        float shadowCascadeDistances[4]= {0.0f, 0.0f, 0.0f, 0.0f}; // per-cascade far split (view depth)
        // x=enabled (0 off, 1 PCF depth compare, 2 EVSM moments), y=numCascades, z=depthBias, w=strength
        float shadowParams[4]          = {0.0f, 1.0f, 0.0001f, 1.0f};
        // x=normalBias, y=cascadeBlend, z=toneMapping mode, w=enableNormalMaps
        float shadowParams2[4]         = {0.0f, 0.0f, 0.0f, 0.0f};

        // Directional PCSS, read only under VT_FEATURE_PCSS_SHADOWS.
        // x=filterSamples, y=blockerSamples, z=penumbraSize, w=penumbraFalloff
        float pcssParams[4]            = {16.0f, 16.0f, 1.0f, 1.0f};
        float pcssCascadeRadii[4]       = {1.0f, 1.0f, 1.0f, 1.0f};
        float pcssCascadeDepthRanges[4] = {1.0f, 1.0f, 1.0f, 1.0f};

        // Local shadows, two slots: spots by matrix, omnis by distance against the cube.
        float localShadowMatrix0[16]   = {};   // spot slot 0 world → atlas UV+depth
        float localShadowMatrix1[16]   = {};   // spot slot 1
        // x=depthBias, y=normalBias, z=intensity, w=isOmni(0/1)
        float localShadowParams0[4]    = {0.0001f, 0.0f, 1.0f, 0.0f};
        float localShadowParams1[4]    = {0.0001f, 0.0f, 1.0f, 0.0f};
        // Omni cubemap params. x=near, y=far, z=RELATIVE depthBias, w=intensity
        float omniShadowParams0[4]     = {0.01f, 100.0f, 0.0001f, 1.0f};
        float omniShadowParams1[4]     = {0.01f, 100.0f, 0.0001f, 1.0f};
        // Local PCSS per slot, a runtime branch: x blocker-search radius in UV (0 off),
        // y near, z far, w 1 for VSM.
        float localShadowPcss0[4]      = {0.0f, 0.01f, 100.0f, 0.0f};
        float localShadowPcss1[4]      = {0.0f, 0.01f, 100.0f, 0.0f};

        // Cookies, two slots per kind: spot world -> UV projection, omni world transform.
        float cookieMatrix2D0[16]      = {};
        float cookieMatrix2D1[16]      = {};
        float cookieMatrixCube0[16]    = {};
        float cookieMatrixCube1[16]    = {};
        // x=intensity, y=cookieFalloff, z=CookieChannel, w=pad
        float cookieParams2D0[4]       = {1.0f, 1.0f, 0.0f, 0.0f};
        float cookieParams2D1[4]       = {1.0f, 1.0f, 0.0f, 0.0f};
        float cookieParamsCube0[4]     = {1.0f, 1.0f, 0.0f, 0.0f};
        float cookieParamsCube1[4]     = {1.0f, 1.0f, 0.0f, 0.0f};

        // xyz sky dome centre, w flags: bit0 has skybox cube, bit1 dome projection.
        float skyParams2[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        // Nine premultiplied irradiance SH coefficients.
        float ambientSH[9][4] = {};
        float clusterBoundsMin[4] = {};
        float clusterBoundsRange[4] = {};
        float clusterCellsCountByBoundsSize[4] = {};
        uint32_t clusterParams[4] = {};
        uint32_t clusterParams2[4] = {};
        float reflectionProbeBoxMin[4] = {};
        float reflectionProbeBoxMax[4] = {};
        float reflectionProbePosition[4] = {};
        float reflectionProbeParams[4] = {};

        // SSR projection and clips. z/w: whether the colour and depth grabs are bound (both
        // binders write them).
        float viewProjection[16] = {};
        float cameraNearFar[4]   = {0.1f, 1000.0f, 0.0f, 0.0f};

        // Nishita atmosphere (96 bytes), copied in by setAtmosphereUniforms. Defaults the Scene's.
        float atmoPlanetCenterAndRadius[4]  = {0.0f, 0.0f, 0.0f, 6371000.0f};
        float atmoRadiusAndSunIntensity[4]  = {6471000.0f, 22.0f, 0.9998f, 0.0f};
        float atmoRayleighCoeffAndScale[4]  = {5.5e-6f, 13.0e-6f, 22.4e-6f, 8500.0f};
        float atmoMieCoeffAndScale[4]       = {21.0e-6f, 1200.0f, 0.758f, 0.0f};
        float atmoSunDirection[4]           = {0.0f, 1.0f, 0.0f, 0.0f};
        float atmoCameraAltitudeAndParams[4] = {0.0f, 32.0f, 8.0f, 0.0f};

        // Blurred planar reflection (defaults match ReflectionBlurParams). xy 1/viewport, zw viewport.
        float screenInvResolution[4]    = {0.0f, 0.0f, 0.0f, 0.0f};
        // x = intensity, y = blurAmount, z = fadeStrength, w = angleFade
        float reflectionParams[4]       = {1.0f, 0.0f, 1.0f, 0.5f};
        float reflectionFadeColor[4]    = {0.5f, 0.5f, 0.5f, 0.0f};
        // x planeDistance, y heightRange, z colour map bound, w depth map bound
        float reflectionDepthParams[4]  = {0.0f, 10.0f, 0.0f, 0.0f};

        // [0] bit 5: linear HDR output for a camera frame. [1] the DebugShaderPass mode.
        // [2] contact shadow mask lane, [3] the Hi-Z pyramid lane.
        uint32_t flagsAndPad[4] = {};

        // Directional shadow slot 1, lane for lane as slot 0.
        float dirShadow1Matrices[64]              = {};
        float dirShadow1CascadeDistances[4]       = {0.0f, 0.0f, 0.0f, 0.0f};
        float dirShadow1Params[4]                 = {0.0f, 1.0f, 0.0001f, 1.0f};
        float dirShadow1Params2[4]                = {0.0f, 0.0f, 0.0f, 0.0f};
        float dirShadow1PcssParams[4]             = {16.0f, 16.0f, 1.0f, 1.0f};
        float dirShadow1PcssCascadeRadii[4]       = {1.0f, 1.0f, 1.0f, 1.0f};
        float dirShadow1PcssCascadeDepthRanges[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        // Scene::skyboxRotation by columns (first w: "rotated").
        float skyboxRotation[12]                  = {1.0f, 0.0f, 0.0f, 0.0f,
                                                     0.0f, 1.0f, 0.0f, 0.0f,
                                                     0.0f, 0.0f, 1.0f, 0.0f};
        // Spot cookie 2x2 per 2D cookie slot, mat2 columns.
        float cookieTransform2D[8]                = {1.0f, 0.0f, 0.0f, 1.0f,
                                                     1.0f, 0.0f, 0.0f, 1.0f};
        // Opacity-dither offset while the camera jitters for TAA.
        float ditherJitter[4]                     = {0.0f, 0.0f, 0.0f, 0.0f};
        // The application's UserShaderData, for its own chunk overrides.
        float userData[16]                        = {};
        // SkyHazeData lane for lane, read only under VT_FEATURE_SKY_HAZE.
        float hazeSunDir[4]                       = {0.0f, 1.0f, 0.0f, 0.0f};
        float hazeBetaR[4]                        = {};
        float hazeBetaM[4]                        = {};
        float hazeNight[4]                        = {};
        float hazeNightParams[4]                  = {};
        float hazeRotation[12]                    = {1.0f, 0.0f, 0.0f, 0.0f,
                                                     0.0f, 1.0f, 0.0f, 0.0f,
                                                     0.0f, 0.0f, 1.0f, 0.0f};
        float hazeParams[4]                       = {};   // density, 1 / height, base height
        // The probe volume of the camera drawn (VT_FEATURE_PROBE_VOLUME).
        ProbeVolumeBlock probeVolume;
        // The Hillaire atmosphere (AtmosphereLutBinding), written by both binders.
        uint32_t atmosphereLanes[4] = {};
        float atmosphereAerial[4] = {32000.0f, 1.0f, 0.0f, 0.0f};
    };
    static_assert(sizeof(GpuLightBlock) == 112);
    static_assert(sizeof(LightingBlock) == 3360, "the shaders of both backends declare this size");
    static_assert(sizeof(LightingBlock) % 16 == 0);

    /// The six atmosphere vec4s, first member through last.
    inline constexpr size_t kLightingBlockAtmosphereOffset = offsetof(LightingBlock, atmoPlanetCenterAndRadius);
    inline constexpr size_t kLightingBlockAtmosphereBytes =
        offsetof(LightingBlock, atmoCameraAltitudeAndParams) + sizeof(LightingBlock::atmoCameraAltitudeAndParams) -
        kLightingBlockAtmosphereOffset;
    static_assert(kLightingBlockAtmosphereBytes == 96);

    /// The textures the block refers to, null where a slot is unused.
    struct LightingBlockTextures
    {
        Texture* shadowMap[2] = {nullptr, nullptr};        // directional slots 0 and 1
        Texture* localShadowMap[2] = {nullptr, nullptr};   // spot slots (EVSM moments when localVsm)
        bool localVsm[2] = {false, false};
        Texture* omniShadowCube[2] = {nullptr, nullptr};
        Texture* cookie2D[2] = {nullptr, nullptr};
        Texture* cookieCube[2] = {nullptr, nullptr};
    };

    /// Lays `derived` out in the block. Fields a backend owns (grab flags, reflection blur,
    /// clusters, debug pass, environment, sky rotation, dither, atmosphere) are left alone.
    void packLightingBlock(LightingBlock& block, LightingBlockTextures& textures, const DerivedLighting& derived,
        const ShadowParams& shadowParams, const Vector3& cameraPosition, float exposure, int toneMapping,
        bool enableNormalMaps);
}

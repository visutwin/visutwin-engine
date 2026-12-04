// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Metal uniform packing, ring-buffer allocation and per-pass deduplication.
//
#pragma once

#include <array>
#include <cstdint>
#include <simd/simd.h>
#include <vector>
#include <Metal/Metal.hpp>

#include "core/math/quaternion.h"
#include "platform/graphics/uniformBinder.h"
#include "scene/constants.h"

namespace visutwin::canvas
{
    struct Color;
    class Material;
    struct Matrix4;
    class MetalUniformRingBuffer;
    class Texture;
    struct Vector3;
    struct FogParams;
    struct GpuLightData;
    struct MaterialUniforms;
    struct ShadowParams;

    /// Metal uniform binding: packs the blocks and uploads each only when it changed.
    class MetalUniformBinder : public UniformBinder
    {
    public:
        using UniformBinder::LightingUniforms;

        // ---------------------------------------------------------------
        // Per-frame uniform setters (called by renderer before draw loop)
        // ---------------------------------------------------------------

        void setTransformUniforms(MTL::RenderCommandEncoder* encoder,
            MetalUniformRingBuffer* transformRing,
            const Matrix4& viewProjection, const Matrix4& model, float ditherId);

        void setLightingUniforms(const Color& ambientColor, const std::vector<GpuLightData>& lights,
            const Vector3& cameraPosition, bool enableNormalMaps, float exposure,
            const FogParams& fogParams, const ShadowParams& shadowParams,
            int toneMapping = 0, const Vector3* ambientSH = nullptr,
            const Matrix4* viewProjection = nullptr, uint32_t meshLightMask = MASK_AFFECT_DYNAMIC);

        void setSkyboxRotation(const Quaternion& rotation);
        void setDitherJitter(const Vector4& jitter);
        void setUserData(const float (&values)[16]);
        void setProbeVolume(const ProbeVolumeBlock& block);
        void setEnvironmentUniforms(Texture* envAtlas, float skyboxIntensity, float skyboxMip,
            const Vector3& skyDomeCenter, bool isDome, Texture* skyboxCubeMap);

        void setReflectionProbeUniforms(Texture* cubemap, const Vector3& boxMin,
            const Vector3& boxMax, bool boxProjection, float intensity, float maxLod);
        void setCameraClipPlanes(float nearClip, float farClip);
        void setDebugShaderPass(uint32_t mode);

        void setAtmosphereUniforms(const void* data, size_t size);

        // The setters below run on EVERY draw, so each bumps the lighting version only when a
        // value differs: an unconditional bump would re-upload the block per draw.

        void setScreenResolution(float width, float height)
        {
            if (width > 0.0f && height > 0.0f) {
                writeLightingIfChanged(_lightingUniforms.screenInvResolution,
                    {1.0f / width, 1.0f / height, width, height});
            }
        }

        void setReflectionBlurParams(float intensity, float blurAmount, float fadeStrength, float angleFade,
            float fadeR, float fadeG, float fadeB)
        {
            writeLightingIfChanged(_lightingUniforms.reflectionParams,
                {intensity, blurAmount, fadeStrength, angleFade});
            writeLightingIfChanged(_lightingUniforms.reflectionFadeColor, {fadeR, fadeG, fadeB, 0.0f});
        }

        /// zw flag whether the reflection and its depth map are bound (both binders write them).
        void setReflectionDepthParams(float planeDistance, float heightRange, bool hasReflection,
            bool hasReflectionDepth)
        {
            writeLightingIfChanged(_lightingUniforms.reflectionDepthParams,
                {planeDistance, (heightRange > 0.001f) ? heightRange : 0.001f,
                 hasReflection ? 1.0f : 0.0f, hasReflectionDepth ? 1.0f : 0.0f});
        }

        /// Whether the scene colour and depth grabs are bound (cameraNearFar.zw; both binders).
        void setGrabFlags(bool hasSceneColor, bool hasSceneDepth)
        {
            writeLightingIfChanged(_lightingUniforms.cameraNearFar,
                {_lightingUniforms.cameraNearFar[0], _lightingUniforms.cameraNearFar[1],
                 hasSceneColor ? 1.0f : 0.0f, hasSceneDepth ? 1.0f : 0.0f});
        }

        void setClusterParams(const float* boundsMin, const float* boundsRange,
            const float* cellsCountByBoundsSize,
            int cellsX, int cellsY, int cellsZ, int maxLightsPerCell,
            int numClusteredLights)
        {
            _lightingUniforms.clusterBoundsMin[0] = boundsMin[0];
            _lightingUniforms.clusterBoundsMin[1] = boundsMin[1];
            _lightingUniforms.clusterBoundsMin[2] = boundsMin[2];
            _lightingUniforms.clusterBoundsMin[3] = 0.0f;

            _lightingUniforms.clusterBoundsRange[0] = boundsRange[0];
            _lightingUniforms.clusterBoundsRange[1] = boundsRange[1];
            _lightingUniforms.clusterBoundsRange[2] = boundsRange[2];
            _lightingUniforms.clusterBoundsRange[3] = 0.0f;

            _lightingUniforms.clusterCellsCountByBoundsSize[0] = cellsCountByBoundsSize[0];
            _lightingUniforms.clusterCellsCountByBoundsSize[1] = cellsCountByBoundsSize[1];
            _lightingUniforms.clusterCellsCountByBoundsSize[2] = cellsCountByBoundsSize[2];
            _lightingUniforms.clusterCellsCountByBoundsSize[3] = 0.0f;

            _lightingUniforms.clusterParams[0] = static_cast<uint32_t>(cellsX);
            _lightingUniforms.clusterParams[1] = static_cast<uint32_t>(cellsY);
            _lightingUniforms.clusterParams[2] = static_cast<uint32_t>(cellsZ);
            _lightingUniforms.clusterParams[3] = static_cast<uint32_t>(maxLightsPerCell);

            _lightingUniforms.clusterParams2[0] = static_cast<uint32_t>(numClusteredLights);
            // [1] is the draw's accepted cluster-light mask bit, set by setLightingUniforms.
            _lightingUniforms.clusterParams2[2] = 0u;
            _lightingUniforms.clusterParams2[3] = 0u;
            markLightingChanged();
        }

        // ---------------------------------------------------------------
        // Per-draw uniform submission with deduplication (called from draw())
        // ---------------------------------------------------------------

        /**
         * Uploads the material-slot and lighting blocks for one draw, reusing earlier uploads.
         * `materialKey`: the Material, sharedDefaultBlockKey() for a draw with no material, or
         * nullptr for a block nothing may share (a quad's). A block is reused only while key
         * AND `materialVersion` (uniformsVersion(), else 0) match.
         */
        void submitPerDrawUniforms(MTL::RenderCommandEncoder* encoder,
            MetalUniformRingBuffer* uniformRing,
            const void* materialKey,
            uint64_t materialVersion,
            const void* uniformData,
            size_t uniformSize,
            bool hdrPass, uint32_t contactShadowLane, uint32_t hiZLane, const AtmosphereLutBinding& atmosphere);

        /// The materialKey of a draw that has no material and no block of its own.
        [[nodiscard]] static const void* sharedDefaultBlockKey();

        // ---------------------------------------------------------------
        // UniformBinder interface
        // ---------------------------------------------------------------

        void resetPassState() override;

        /// The ring buffers a new pass's encoder holds at slots 2 and 3 / 4.
        void noteRingBuffersBound(MTL::Buffer* transformBuffer, MTL::Buffer* uniformBuffer)
        {
            _encoderTransformBuffer = transformBuffer;
            _encoderMaterialBuffer = uniformBuffer;
            _encoderLightingBuffer = uniformBuffer;
        }

        [[nodiscard]] bool isMaterialChanged(const Material* mat) const override;

        [[nodiscard]] Texture* envAtlasTexture() const override { return _envAtlasTexture; }
        [[nodiscard]] Texture* skyboxCubeMapTexture() const override { return _skyboxCubeMapTexture; }
        [[nodiscard]] Texture* reflectionProbeCubeTexture() const override { return _reflectionProbeCubeTexture; }
        [[nodiscard]] Texture* shadowTexture() const override { return _shadowTexture; }
        [[nodiscard]] Texture* shadowTexture1() const { return _shadowTexture1; }
        [[nodiscard]] Texture* localShadowTexture0() const override { return _localShadowTexture0; }
        [[nodiscard]] Texture* localShadowTexture1() const override { return _localShadowTexture1; }
        [[nodiscard]] Texture* localVsmTexture0() const { return _localVsmTexture0; }
        [[nodiscard]] Texture* localVsmTexture1() const { return _localVsmTexture1; }
        [[nodiscard]] Texture* cookieTexture2D0() const override { return _cookieTexture2D0; }
        [[nodiscard]] Texture* cookieTexture2D1() const override { return _cookieTexture2D1; }
        [[nodiscard]] Texture* cookieTextureCube0() const override { return _cookieTextureCube0; }
        [[nodiscard]] Texture* cookieTextureCube1() const override { return _cookieTextureCube1; }
        [[nodiscard]] Texture* omniShadowCube0() const override { return _omniShadowCube0; }
        [[nodiscard]] Texture* omniShadowCube1() const override { return _omniShadowCube1; }

    private:
        // Scene textures the device binds per draw.
        Texture* _envAtlasTexture = nullptr;
        Texture* _skyboxCubeMapTexture = nullptr;
        Texture* _reflectionProbeCubeTexture = nullptr;
        Texture* _shadowTexture = nullptr;
        Texture* _shadowTexture1 = nullptr;
        Texture* _localShadowTexture0 = nullptr;
        Texture* _localShadowTexture1 = nullptr;
        Texture* _localVsmTexture0 = nullptr;
        Texture* _localVsmTexture1 = nullptr;
        Texture* _cookieTexture2D0 = nullptr;
        Texture* _cookieTexture2D1 = nullptr;
        Texture* _cookieTextureCube0 = nullptr;
        Texture* _cookieTextureCube1 = nullptr;
        Texture* _omniShadowCube0 = nullptr;
        Texture* _omniShadowCube1 = nullptr;

        // SceneData (VP matrix) dedup.
        bool _sceneDataBoundThisPass = false;
        simd::float4x4 _cachedSceneVP{};

        // Every writer of _lightingUniforms calls this (or writeLightingIfChanged): draws compare
        // the version, so a writer that forgets leaves them on the old block (Debug asserts).
        void markLightingChanged() { ++_lightingVersion; }

        /// Writes one field of the lighting block and bumps the version, if it differs.
        void writeLightingIfChanged(float (&field)[4], const std::array<float, 4>& value)
        {
            if (field[0] != value[0] || field[1] != value[1] || field[2] != value[2] || field[3] != value[3]) {
                field[0] = value[0];
                field[1] = value[1];
                field[2] = value[2];
                field[3] = value[3];
                markLightingChanged();
            }
        }

        // The last upload is compared exactly when the version moved (same values cost nothing).
        bool _lightingBoundThisPass = false;
        uint64_t _lightingVersion = 1;
        uint64_t _lastLightingVersion = 0;
        LightingUniforms _lastLightingUniforms{};
        size_t _lastLightingOffset = 0;

        bool _materialBoundThisPass = false;
        const void* _lastMaterialKey = nullptr;
        uint64_t _lastMaterialVersion = 0;
        size_t _lastMaterialOffset = 0;
        // The default block shared by every material-less draw of the pass.
        bool _defaultBlockBoundThisPass = false;
        size_t _defaultBlockOffset = 0;
        bool _materialOffsetSetThisPass = false;
        size_t _encoderMaterialOffset = 0;
        // The buffers at slots 2, 3 and 4; a ring that grew mid-pass is bound anew, not by offset.
        MTL::Buffer* _encoderTransformBuffer = nullptr;
        MTL::Buffer* _encoderMaterialBuffer = nullptr;
        MTL::Buffer* _encoderLightingBuffer = nullptr;
        // The buffer the cached offsets point into; a new one drops them (syncUniformRing).
        MTL::Buffer* _cachedOffsetsBuffer = nullptr;
        void syncUniformRing(const MetalUniformRingBuffer* uniformRing);
    };
}

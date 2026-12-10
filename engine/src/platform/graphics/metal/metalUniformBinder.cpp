// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Metal uniform packing, ring-buffer allocation and per-pass deduplication.
//
#include "metalUniformBinder.h"

#include "platform/graphics/lightingBlock.h"
#include "platform/graphics/lightingDerivation.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <iterator>
#include "metalUniformRingBuffer.h"
#include "metalUtils.h"
#include "core/math/color.h"
#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "core/utils.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/texture.h"
#include "scene/constants.h"
#include "scene/materials/material.h"

namespace visutwin::canvas
{
    using metal::toSimdMatrix;

    namespace
    {
        struct SceneData
        {
            simd::float4x4 projViewMatrix;
        };

        struct ModelData
        {
            simd::float4x4 modelMatrix;
            simd::float4x4 normalMatrix;
        };
    }

    // -----------------------------------------------------------------------
    // Transform uniforms
    // -----------------------------------------------------------------------

    void MetalUniformBinder::setTransformUniforms(MTL::RenderCommandEncoder* encoder,
        MetalUniformRingBuffer* transformRing,
        const Matrix4& viewProjection, const Matrix4& model, const float ditherId)
    {
        if (!encoder) {
            return;
        }

        // The view-projection at slot 1, sent when it changes.
        const SceneData sceneData{toSimdMatrix(viewProjection)};
        if (!_sceneDataBoundThisPass ||
            std::memcmp(&sceneData.projViewMatrix, &_cachedSceneVP, sizeof(simd::float4x4)) != 0) {
            encoder->setVertexBytes(&sceneData, sizeof(SceneData), 1);
            // The fragment stage too: a VSM spot shadow recovers the light from it.
            encoder->setFragmentBytes(&sceneData, sizeof(SceneData), 1);
            _cachedSceneVP = sceneData.projViewMatrix;
            _sceneDataBoundThisPass = true;
        }

        // The normal matrix keeps the determinant's SIGN: a mirrored mesh depends on it
        // (AGENTS.md, normals and mirrored meshes).
        ModelData modelData{
            toSimdMatrix(model),
            toSimdMatrix(model.normalMatrix())
        };
        // The dither offset rides in the model's [0].w; the normal matrix is built without it.
        modelData.modelMatrix.columns[0][3] = ditherId;
        const size_t transformOffset = transformRing->allocate(&modelData, sizeof(ModelData));
        // The fragment stage too: drawModel() in a fragment chunk reads it, as on Vulkan.
        if (transformRing->buffer() != _encoderTransformBuffer) {
            encoder->setVertexBuffer(transformRing->buffer(), transformOffset, 2);
            encoder->setFragmentBuffer(transformRing->buffer(), transformOffset, 2);
            _encoderTransformBuffer = transformRing->buffer();
        } else {
            encoder->setVertexBufferOffset(transformOffset, 2);
            encoder->setFragmentBufferOffset(transformOffset, 2);
        }
    }

    // -----------------------------------------------------------------------
    // Lighting uniforms
    // -----------------------------------------------------------------------

    void MetalUniformBinder::setLightingUniforms(const Color& ambientColor,
        const std::vector<GpuLightData>& lights, const Vector3& cameraPosition,
        const bool enableNormalMaps, const float exposure,
        const FogParams& fogParams, const ShadowParams& shadowParams,
        const int toneMapping, const Vector3* ambientSH, const Matrix4* viewProjection,
        const uint32_t meshLightMask)
    {
        // deriveLighting and packLightingBlock are shared with Vulkan; this keeps the textures.
        markLightingChanged();
        auto& lu = _lightingUniforms;
        const DerivedLighting derived = deriveLighting(ambientColor, lights, std::size(lu.lights),
            fogParams, shadowParams, ambientSH, viewProjection, meshLightMask);
        LightingBlockTextures textures;
        packLightingBlock(lu, textures, derived, shadowParams, cameraPosition, exposure, toneMapping,
            enableNormalMaps);

        _shadowTexture = textures.shadowMap[0];
        _shadowTexture1 = textures.shadowMap[1];
        // A VSM spot's moments cannot sit in a depth2d slot: they go to 37 / 38 instead.
        _localShadowTexture0 = textures.localVsm[0] ? nullptr : textures.localShadowMap[0];
        _localShadowTexture1 = textures.localVsm[1] ? nullptr : textures.localShadowMap[1];
        _localVsmTexture0 = textures.localVsm[0] ? textures.localShadowMap[0] : nullptr;
        _localVsmTexture1 = textures.localVsm[1] ? textures.localShadowMap[1] : nullptr;
        _omniShadowCube0 = textures.omniShadowCube[0];
        _omniShadowCube1 = textures.omniShadowCube[1];
        _cookieTexture2D0 = textures.cookie2D[0];
        _cookieTexture2D1 = textures.cookie2D[1];
        _cookieTextureCube0 = textures.cookieCube[0];
        _cookieTextureCube1 = textures.cookieCube[1];
    }

    // -----------------------------------------------------------------------
    // Environment uniforms
    // -----------------------------------------------------------------------

    void MetalUniformBinder::setCameraClipPlanes(const float nearClip, const float farClip)
    {
        _lightingUniforms.cameraNearFar[0] = nearClip;
        _lightingUniforms.cameraNearFar[1] = farClip;
        markLightingChanged();
    }

    void MetalUniformBinder::setDebugShaderPass(const uint32_t mode)
    {
        // flagsAndPad[0] is the bitfield; [1] carries the debug pass mode as a plain value.
        _lightingUniforms.flagsAndPad[1] = mode;
        markLightingChanged();
    }

    void MetalUniformBinder::setReflectionProbeUniforms(Texture* cubemap, const Vector3& boxMin,
        const Vector3& boxMax, const bool boxProjection, const float intensity, const float maxLod)
    {
        _reflectionProbeCubeTexture = cubemap;
        markLightingChanged();
        boxMin.store(_lightingUniforms.reflectionProbeBoxMin);
        boxMax.store(_lightingUniforms.reflectionProbeBoxMax);
        ((boxMin + boxMax) * 0.5f).store(_lightingUniforms.reflectionProbePosition);
        _lightingUniforms.reflectionProbeParams[0] = boxProjection ? 1.0f : 0.0f;
        _lightingUniforms.reflectionProbeParams[1] = intensity;
        _lightingUniforms.reflectionProbeParams[2] = maxLod;
        // w: the cube stores linear colours (an HDR probe), read without the sRGB decode.
        _lightingUniforms.reflectionProbeParams[3] = cubemap && isFloatPixelFormat(cubemap->format()) ? 1.0f : 0.0f;
    }

    void MetalUniformBinder::setSkyboxRotation(const Quaternion& rotation)
    {
        const Matrix4 r = Matrix4::trs(Vector3(0.0f), rotation, Vector3(1.0f));
        float columns[12] = {};
        for (int i = 0; i < 3; ++i) {
            const Vector4 c = r.getColumn(i);
            columns[i * 4 + 0] = c.getX();
            columns[i * 4 + 1] = c.getY();
            columns[i * 4 + 2] = c.getZ();
        }
        // w of the first column says "rotated", so an unrotated sky skips the multiply.
        const bool identity = columns[0] == 1.0f && columns[5] == 1.0f && columns[10] == 1.0f;
        columns[3] = identity ? 0.0f : 1.0f;
        if (std::memcmp(columns, _lightingUniforms.skyboxRotation, sizeof(columns)) == 0) {
            return;
        }
        std::memcpy(_lightingUniforms.skyboxRotation, columns, sizeof(columns));
        markLightingChanged();
    }

    void MetalUniformBinder::setDitherJitter(const Vector4& jitter)
    {
        const float value[4] = {jitter.getX(), jitter.getY(), jitter.getZ(), jitter.getW()};
        if (std::memcmp(value, _lightingUniforms.ditherJitter, sizeof(value)) == 0) {
            return;
        }
        std::memcpy(_lightingUniforms.ditherJitter, value, sizeof(value));
        markLightingChanged();
    }

    void MetalUniformBinder::setUserData(const float (&values)[16])
    {
        if (std::memcmp(values, _lightingUniforms.userData, sizeof(values)) == 0) {
            return;
        }
        std::memcpy(_lightingUniforms.userData, values, sizeof(values));
        markLightingChanged();
    }

    void MetalUniformBinder::setProbeVolume(const ProbeVolumeBlock& block)
    {
        if (std::memcmp(&block, &_lightingUniforms.probeVolume, sizeof(block)) == 0) {
            return;
        }
        _lightingUniforms.probeVolume = block;
        markLightingChanged();
    }

    void MetalUniformBinder::setEnvironmentUniforms(Texture* envAtlas, const float skyboxIntensity,
        const float skyboxMip, const Vector3& skyDomeCenter, const bool isDome,
        Texture* skyboxCubeMap)
    {
        _envAtlasTexture = envAtlas;
        _skyboxCubeMapTexture = skyboxCubeMap;
        markLightingChanged();

        // skyParams2: xyz = dome center, w = flags (bit0 cubemap, bit1 dome).
        skyDomeCenter.store(_lightingUniforms.skyParams2);
        _lightingUniforms.skyParams2[3] = static_cast<float>(
            (skyboxCubeMap ? 1u : 0u) | (isDome ? 2u : 0u));

        _lightingUniforms.envParams[0] = skyboxIntensity;
        _lightingUniforms.envParams[1] = envAtlas ? 1.0f : 0.0f;
        if (envAtlas || skyboxCubeMap) {
            _lightingUniforms.envParams[2] = static_cast<float>(sceneEnvEncodingOf(envAtlas, skyboxCubeMap));
        }
        _lightingUniforms.envParams[3] = skyboxMip;
    }

    // -----------------------------------------------------------------------
    // Atmosphere uniforms
    // -----------------------------------------------------------------------

    void MetalUniformBinder::setAtmosphereUniforms(const void* data, const size_t size)
    {
        // Laid out like the Scene's storage, so the block copies straight in; a short one writes
        // its prefix only.
        if (!data || size == 0 || size > kLightingBlockAtmosphereBytes) {
            return;
        }
        auto* dst = reinterpret_cast<uint8_t*>(&_lightingUniforms) + kLightingBlockAtmosphereOffset;
        if (std::memcmp(dst, data, size) == 0) {
            return;
        }
        std::memcpy(dst, data, size);
        markLightingChanged();
    }

    // -----------------------------------------------------------------------
    // Per-draw uniform submission with deduplication
    // -----------------------------------------------------------------------

    const void* MetalUniformBinder::sharedDefaultBlockKey()
    {
        static const char key = 0;
        return &key;
    }

    void MetalUniformBinder::submitPerDrawUniforms(MTL::RenderCommandEncoder* encoder,
        MetalUniformRingBuffer* uniformRing,
        const void* materialKey,
        const uint64_t materialVersion,
        const void* uniformData,
        const size_t uniformSize,
        const bool hdrPass, const uint32_t contactShadowLane, const uint32_t hiZLane,
        const AtmosphereLutBinding& atmosphere)
    {
        // Slot 3 reuses the previous draw's upload, or the pass's default block. A null key is
        // NEVER reused: every quad draw would otherwise read the first quad's block.
        syncUniformRing(uniformRing);
        size_t materialOffset;
        if (materialKey != nullptr && _materialBoundThisPass && materialKey == _lastMaterialKey
            && materialVersion == _lastMaterialVersion) {
            materialOffset = _lastMaterialOffset;
        } else if (materialKey == sharedDefaultBlockKey() && _defaultBlockBoundThisPass) {
            materialOffset = _defaultBlockOffset;
        } else {
            materialOffset = uniformRing->allocate(uniformData, uniformSize);
            syncUniformRing(uniformRing);
            if (materialKey == sharedDefaultBlockKey()) {
                _defaultBlockOffset = materialOffset;
                _defaultBlockBoundThisPass = true;
            }
        }
        _lastMaterialKey = materialKey;
        _lastMaterialVersion = materialVersion;
        _lastMaterialOffset = materialOffset;
        _materialBoundThisPass = true;
        // Nothing else moves slot 3's offset within a pass, so an unchanged offset is
        // already on the encoder.
        if (uniformRing->buffer() != _encoderMaterialBuffer) {
            encoder->setFragmentBuffer(uniformRing->buffer(), materialOffset, 3);
            encoder->setVertexBuffer(uniformRing->buffer(), materialOffset, 3);
            _encoderMaterialBuffer = uniformRing->buffer();
            _encoderMaterialOffset = materialOffset;
            _materialOffsetSetThisPass = true;
        } else if (!_materialOffsetSetThisPass || materialOffset != _encoderMaterialOffset) {
            encoder->setFragmentBufferOffset(materialOffset, 3);
            encoder->setVertexBufferOffset(materialOffset, 3);
            _encoderMaterialOffset = materialOffset;
            _materialOffsetSetThisPass = true;
        }

        // Bit 5: linear HDR output under a camera frame.
        const uint32_t flags = hdrPass
            ? (_lightingUniforms.flagsAndPad[0] | (1u << 5))
            : (_lightingUniforms.flagsAndPad[0] & ~(1u << 5));
        if (flags != _lightingUniforms.flagsAndPad[0]) {
            _lightingUniforms.flagsAndPad[0] = flags;
            markLightingChanged();
        }
        // The bindless lane of the contact shadow mask, the device's for the pass being drawn.
        if (contactShadowLane != _lightingUniforms.flagsAndPad[2]) {
            _lightingUniforms.flagsAndPad[2] = contactShadowLane;
            markLightingChanged();
        }
        if (hiZLane != _lightingUniforms.flagsAndPad[3]) {
            _lightingUniforms.flagsAndPad[3] = hiZLane;
            markLightingChanged();
        }
        if (std::memcmp(atmosphere.lanes, _lightingUniforms.atmosphereLanes, sizeof(atmosphere.lanes)) != 0 ||
            std::memcmp(atmosphere.aerial, _lightingUniforms.atmosphereAerial, sizeof(atmosphere.aerial)) != 0) {
            std::memcpy(_lightingUniforms.atmosphereLanes, atmosphere.lanes, sizeof(atmosphere.lanes));
            std::memcpy(_lightingUniforms.atmosphereAerial, atmosphere.aerial, sizeof(atmosphere.aerial));
            markLightingChanged();
        }

        // Slot 4: compare the VERSION, never hash the block per draw (AGENTS.md); compared
        // exactly only when the version moved.
        if (!_lightingBoundThisPass || _lightingVersion != _lastLightingVersion) {
            if (!_lightingBoundThisPass ||
                std::memcmp(&_lightingUniforms, &_lastLightingUniforms, sizeof(LightingUniforms)) != 0) {
                _lastLightingOffset = uniformRing->allocate(&_lightingUniforms, sizeof(LightingUniforms));
                // A growth here leaves slot 3's cached offsets in the old buffer: drop them.
                syncUniformRing(uniformRing);
                std::memcpy(&_lastLightingUniforms, &_lightingUniforms, sizeof(LightingUniforms));
                // Moved only here. The vertex stage gets it too (the grid reads the camera from it).
                if (uniformRing->buffer() != _encoderLightingBuffer) {
                    encoder->setFragmentBuffer(uniformRing->buffer(), _lastLightingOffset, 4);
                    encoder->setVertexBuffer(uniformRing->buffer(), _lastLightingOffset, 4);
                    _encoderLightingBuffer = uniformRing->buffer();
                } else {
                    encoder->setFragmentBufferOffset(_lastLightingOffset, 4);
                    encoder->setVertexBufferOffset(_lastLightingOffset, 4);
                }
                _lightingBoundThisPass = true;
            }
            _lastLightingVersion = _lightingVersion;
        } else {
            // A writer of _lightingUniforms that skipped markLightingChanged() shows here.
            assert(std::memcmp(&_lightingUniforms, &_lastLightingUniforms, sizeof(LightingUniforms)) == 0);
        }
    }

    // -----------------------------------------------------------------------
    // Pass lifecycle
    // -----------------------------------------------------------------------

    bool MetalUniformBinder::isMaterialChanged(const Material* mat) const
    {
        // Same key AND version as the last upload, so an edit mid-pass uploads again.
        return !_materialBoundThisPass || static_cast<const void*>(mat) != _lastMaterialKey
            || (mat && mat->uniformsVersion() != _lastMaterialVersion);
    }

    void MetalUniformBinder::syncUniformRing(const MetalUniformRingBuffer* uniformRing)
    {
        // An offset into the old buffer would read another draw's block in the new one.
        if (uniformRing->buffer() == _cachedOffsetsBuffer) {
            return;
        }
        _cachedOffsetsBuffer = uniformRing->buffer();
        _materialBoundThisPass = false;
        _defaultBlockBoundThisPass = false;
        _lightingBoundThisPass = false;
    }

    void MetalUniformBinder::resetPassState()
    {
        _sceneDataBoundThisPass = false;
        _lightingBoundThisPass = false;
        _materialBoundThisPass = false;
        _lastMaterialKey = nullptr;
        _defaultBlockBoundThisPass = false;
        _materialOffsetSetThisPass = false;
    }
}

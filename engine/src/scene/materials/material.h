// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.10.2025
//
#pragma once

#include "scene/materials/materialMapLanes.h"
#include "scene/materials/materialUniformFields.h"
#include "scene/cullVersion.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <string>
#include <variant>
#include <vector>

#include "core/math/color.h"
#include "core/math/matrix4.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/math/vector4.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/shader.h"
#include "scene/constants.h"

namespace visutwin::canvas
{
    class Texture;

    /**
     * @ingroup group_scene_materials
     * Per-texture UV transform; packed for the GPU as a 3x2 affine matrix.
     */
    struct TextureTransform
    {
        Vector2 tiling{1.0f, 1.0f};
        Vector2 offset{0.0f, 0.0f};
        float rotation = 0.0f;  // degrees

        bool isIdentity() const
        {
            return tiling.x == 1.0f && tiling.y == 1.0f &&
                   offset.x == 0.0f && offset.y == 0.0f &&
                   rotation == 0.0f;
        }
    };

    enum class AlphaMode
    {
        OPAQUE = 0,
        MASK = 1,
        BLEND = 2
    };

    /**
     * @ingroup group_scene_materials
     * Per-draw material block, expanded from the field list in materialUniformFields.h.
     */
    struct MaterialUniforms
    {
#define VT_DECLARE_MATERIAL_FIELD(type, name, ...) \
        VT_MATERIAL_CPP_##type name VT_MATERIAL_DIM_##type = __VA_ARGS__;
        VT_MATERIAL_UNIFORM_FIELDS(VT_DECLARE_MATERIAL_FIELD)
#undef VT_DECLARE_MATERIAL_FIELD
    };

    struct TextureSlot
    {
        int slot = -1;
        Texture* texture = nullptr;
    };

    // The lightmap's texture slot; a mesh instance's own lightmap is bound over it.
    inline constexpr int kLightMapTextureSlot = 19;

    // Binds a mesh instance's own lightmap over the material's lightmap slot; null changes nothing.
    inline void applyInstanceLightMap(std::vector<TextureSlot>& slots, Texture* instanceLightMap)
    {
        if (!instanceLightMap) {
            return;
        }
        for (auto& entry : slots) {
            if (entry.slot == kLightMapTextureSlot) {
                entry.texture = instanceLightMap;
                return;
            }
        }
        slots.push_back({kLightMapTextureSlot, instanceLightMap});
    }

    /**
     * @brief Base class for GPU materials — owns uniform data, texture bindings, blend/depth state, and shader compilation.
     * @ingroup group_scene_materials
     */
    class Material
    {
    public:
        using ParameterValue = std::variant<float, int32_t, uint32_t, bool, Color, Vector2, Vector3, Vector4, Matrix4, Texture*>;
        using ParameterMap = std::unordered_map<std::string, ParameterValue>;

        Material();

        virtual ~Material() = default;

        const std::string& name() const { return _name; }
        void setName(const std::string& name) { _name = name; markUniformsDirty(); }
        bool transparent() const { return _transparent; }
        void setTransparent(const bool value)
        {
            if (_transparent != value) {
                CullVersion::bump();
            }
            _transparent = value;
            markUniformsDirty();
        }
        uint64_t shaderVariantKey() const { return _shaderVariantKey; }
        void setShaderVariantKey(const uint64_t value) { _shaderVariantKey = value; markUniformsDirty(); }
        /// Overrides a forward chunk for this material only (Slang source); wins over the
        /// registry override, and its hash keys the variant.
        void setShaderChunk(const std::string& name, std::string source);
        bool removeShaderChunk(const std::string& name);
        void clearShaderChunks();
        const std::unordered_map<std::string, std::string>& shaderChunkOverrides() const { return _shaderChunkOverrides; }
        uint64_t shaderChunksHash() const { return _shaderChunksHash; }

        /// Keeps `owner` alive as long as the material: textures are held as raw pointers, so a
        /// loader that owns them (the GLB container) hands its texture list in here.
        void retainResource(const std::shared_ptr<const void>& owner)
        {
            if (!owner) {
                return;
            }
            for (const auto& retained : _retainedResources) {
                if (retained == owner) {
                    return;
                }
            }
            _retainedResources.push_back(owner);
        }

        /// The last forward shaders ProgramLibrary::getForwardShader resolved, with their inputs,
        /// so a repeat is a compare. Library-owned; the shader is held weakly.
        struct ForwardShaderMemo
        {
            uint64_t library = 0;          // ProgramLibrary serial; 0 = empty
            uint64_t materialVersion = 0;
            uint64_t state = 0;            // the draw's flags and the library's frame switches
            uint64_t chunksHash = 0;       // the registry's chunk overrides
            std::weak_ptr<Shader> shader;
        };
        /// Two entries, so a material drawn by two cameras a frame is not re-resolved per switch.
        std::array<ForwardShaderMemo, 2>& forwardShaderMemo() const { return _forwardShaderMemo; }
        /// The entry the next resolution replaces, alternating.
        ForwardShaderMemo& nextForwardShaderMemo() const
        {
            _forwardShaderMemoNext = static_cast<uint8_t>((_forwardShaderMemoNext + 1) % _forwardShaderMemo.size());
            return _forwardShaderMemo[_forwardShaderMemoNext];
        }

        const std::shared_ptr<Shader>& shaderOverride() const { return _shaderOverride; }
        void setShaderOverride(const std::shared_ptr<Shader>& shader) { _shaderOverride = shader; markUniformsDirty(); }
        /// What a camera's depth prepass draws a material with a shaderOverride() with: the same vertex
        /// stage and a fragment stage that only discards (one that writes colour loses the depth on
        /// Vulkan). Without one the prepass places the vertices as a standard material's and cuts nothing.
        const std::shared_ptr<Shader>& depthShader() const { return _depthShader; }
        void setDepthShader(const std::shared_ptr<Shader>& shader) { _depthShader = shader; }
        const std::shared_ptr<BlendState>& blendState() const { return _blendState; }
        void setBlendState(const std::shared_ptr<BlendState>& blendState) { _blendState = blendState; markUniformsDirty(); }

        /// The fragment's alpha sets its multisample coverage; no effect single-sampled.
        bool alphaToCoverage() const { return _alphaToCoverage; }
        void setAlphaToCoverage(const bool value) { _alphaToCoverage = value; markUniformsDirty(); }

        /// blendState(), with alpha to coverage on when asked (a copy; the shared state is kept).
        const std::shared_ptr<BlendState>& drawBlendState() const;
        const std::shared_ptr<DepthState>& depthState() const { return _depthState; }
        void setDepthState(const std::shared_ptr<DepthState>& depthState) { _depthState = depthState; markUniformsDirty(); }
        CullMode cullMode() const { return _cullMode; }
        void setCullMode(const CullMode mode) { _cullMode = mode; markUniformsDirty(); }
        const Color& baseColorFactor() const { return _baseColorFactor; }
        void setBaseColorFactor(const Color& value) { _baseColorFactor = value; markUniformsDirty(); }
        Texture* baseColorTexture() const { return _baseColorTexture; }
        void setBaseColorTexture(Texture* texture) { _baseColorTexture = texture; markUniformsDirty(); }
        bool hasBaseColorTexture() const { return _hasBaseColorTexture; }
        void setHasBaseColorTexture(const bool value) { _hasBaseColorTexture = value; markUniformsDirty(); }
        int baseColorUvSet() const { return _baseColorUvSet; }
        void setBaseColorUvSet(const int uvSet) { _baseColorUvSet = uvSet; markUniformsDirty(); }
        Texture* normalTexture() const { return _normalTexture; }
        void setNormalTexture(Texture* texture) { _normalTexture = texture; markUniformsDirty(); }
        float normalScale() const { return _normalScale; }
        void setNormalScale(const float value) { _normalScale = value; markUniformsDirty(); }
        bool hasNormalTexture() const { return _hasNormalTexture; }
        void setHasNormalTexture(const bool value) { _hasNormalTexture = value; markUniformsDirty(); }
        int normalUvSet() const { return _normalUvSet; }
        void setNormalUvSet(const int uvSet) { _normalUvSet = uvSet; markUniformsDirty(); }
        float metallicFactor() const { return _metallicFactor; }
        void setMetallicFactor(const float value) { _metallicFactor = value; markUniformsDirty(); }
        float roughnessFactor() const { return _roughnessFactor; }
        void setRoughnessFactor(const float value) { _roughnessFactor = value; markUniformsDirty(); }
        Texture* metallicRoughnessTexture() const { return _metallicRoughnessTexture; }
        void setMetallicRoughnessTexture(Texture* texture) { _metallicRoughnessTexture = texture; markUniformsDirty(); }
        bool hasMetallicRoughnessTexture() const { return _hasMetallicRoughnessTexture; }
        void setHasMetallicRoughnessTexture(const bool value) { _hasMetallicRoughnessTexture = value; markUniformsDirty(); }
        int metallicRoughnessUvSet() const { return _metallicRoughnessUvSet; }
        void setMetallicRoughnessUvSet(const int uvSet) { _metallicRoughnessUvSet = uvSet; markUniformsDirty(); }
        Texture* occlusionTexture() const { return _occlusionTexture; }
        void setOcclusionTexture(Texture* texture) { _occlusionTexture = texture; markUniformsDirty(); }
        bool hasOcclusionTexture() const { return _hasOcclusionTexture; }
        void setHasOcclusionTexture(const bool value) { _hasOcclusionTexture = value; markUniformsDirty(); }
        int occlusionUvSet() const { return _occlusionUvSet; }
        void setOcclusionUvSet(const int uvSet) { _occlusionUvSet = uvSet; markUniformsDirty(); }
        float occlusionStrength() const { return _occlusionStrength; }
        void setOcclusionStrength(const float value) { _occlusionStrength = value; markUniformsDirty(); }
        /// Whether the scene's reflection probe replaces this material's environment specular
        /// (off by default).
        bool useReflectionProbe() const { return _useReflectionProbe; }
        void setUseReflectionProbe(const bool value) { _useReflectionProbe = value; markUniformsDirty(); }

        /// Takes the ambient diffuse from the active probe volume (VT_FEATURE_PROBE_VOLUME).
        bool probeVolume() const { return _probeVolume; }
        void setProbeVolume(const bool value) { _probeVolume = value; markUniformsDirty(); }
        /// Shows the stored probe of the surface's cell, for probe spheres (VT_FEATURE_PROBE_VOLUME_DEBUG).
        bool probeVolumeDebug() const { return _probeVolumeDebug; }
        void setProbeVolumeDebug(const bool value) { _probeVolumeDebug = value; markUniformsDirty(); }
        /// A probe volume bake's lighting quad (VT_FEATURE_PROBE_LIGHTING).
        bool probeVolumeLighting() const { return _probeVolumeLighting; }
        void setProbeVolumeLighting(const bool value) { _probeVolumeLighting = value; markUniformsDirty(); }
        bool occludeDirect() const { return _occludeDirect; }
        void setOccludeDirect(const bool value) { _occludeDirect = value; markUniformsDirty(); }
        uint32_t occludeSpecular() const { return _occludeSpecular; }
        void setOccludeSpecular(const uint32_t value) { _occludeSpecular = value; markUniformsDirty(); }
        float occludeSpecularIntensity() const { return _occludeSpecularIntensity; }
        void setOccludeSpecularIntensity(const float value) { _occludeSpecularIntensity = value; markUniformsDirty(); }
        const Color& emissiveFactor() const { return _emissiveFactor; }
        void setEmissiveFactor(const Color& value) { _emissiveFactor = value; markUniformsDirty(); }
        Texture* emissiveTexture() const { return _emissiveTexture; }
        void setEmissiveTexture(Texture* texture) { _emissiveTexture = texture; markUniformsDirty(); }
        bool hasEmissiveTexture() const { return _hasEmissiveTexture; }
        void setHasEmissiveTexture(const bool value) { _hasEmissiveTexture = value; markUniformsDirty(); }
        int emissiveUvSet() const { return _emissiveUvSet; }
        void setEmissiveUvSet(const int uvSet) { _emissiveUvSet = uvSet; markUniformsDirty(); }
        const TextureTransform& baseColorTransform() const { return _baseColorTransform; }
        void setBaseColorTransform(const TextureTransform& t) { _baseColorTransform = t; markUniformsDirty(); }
        const TextureTransform& normalTransform() const { return _normalTransform; }
        void setNormalTransform(const TextureTransform& t) { _normalTransform = t; markUniformsDirty(); }
        const TextureTransform& metalRoughTransform() const { return _metalRoughTransform; }
        void setMetalRoughTransform(const TextureTransform& t) { _metalRoughTransform = t; markUniformsDirty(); }
        const TextureTransform& occlusionTransform() const { return _occlusionTransform; }
        void setOcclusionTransform(const TextureTransform& t) { _occlusionTransform = t; markUniformsDirty(); }
        const TextureTransform& emissiveTransform() const { return _emissiveTransform; }
        void setEmissiveTransform(const TextureTransform& t) { _emissiveTransform = t; markUniformsDirty(); }
        AlphaMode alphaMode() const { return _alphaMode; }
        // Also resets the blend state, depth state and transparent flag: set those after it.
        void setAlphaMode(AlphaMode mode);

        float alphaCutoff() const { return _alphaCutoff; }
        void setAlphaCutoff(const float value) { _alphaCutoff = value; markUniformsDirty(); }
        /// The picker's id pass: draws `pickColor` as exact 8-bit rgb after the alpha test.
        /// Set on the Picker's private clones only.
        bool pickPass() const { return _pickPass; }
        const Color& pickColor() const { return _pickColor; }
        void setPick(const bool enabled, const Color& color = Color(0.0f, 0.0f, 0.0f, 1.0f))
        {
            _pickPass = enabled;
            _pickColor = color;
            markUniformsDirty();
        }

        bool isSkybox() const { return _isSkybox; }
        void setIsSkybox(const bool value)
        {
            if (_isSkybox != value) {
                CullVersion::bump();
            }
            _isSkybox = value;
            markUniformsDirty();
        }
        void setParameter(const std::string& name, const ParameterValue& value);
        bool removeParameter(const std::string& name);
        void clearParameters();
        const std::unordered_map<std::string, ParameterValue>& parameters() const { return _parameters; }

        /**
         * The packed GPU block, rebuilt only after markUniformsDirty(). Debug builds re-pack on
         * every call and report a mutator that forgot to mark it.
         */
        const MaterialUniforms& packedUniforms() const;

        void markUniformsDirty()
        {
            _uniformsDirty = true;
            _lanesDirty = true;
            _uniformsVersion = nextUniformsVersion();
        }
        /// Moves whenever the packed block may have changed; unique across all materials, so
        /// (material, version) names one pack even after an address is reused.
        uint64_t uniformsVersion() const { return _uniformsVersion; }
        const ParameterValue* parameter(const std::string& name) const;

        virtual void updateUniforms(MaterialUniforms& uniforms) const;

        /// updateUniforms plus the pick id.
        void packAll(MaterialUniforms& uniforms) const;
        /// The draw's map lanes (materialMapLanes.h), packed once per edit beside the block.
        const MaterialMapLanes& packedMapLanes() const;
        /// Writes one slot's lane; a slot without a lane is ignored.
        static void packMapLane(MaterialMapLanes& lanes, int slot, const Texture* texture);

        /// A per-map UV transform as the two rows the shaders read.
        static void packTextureTransform(const TextureTransform& t, float row0[4], float row1[4]);

        /**
         * Re-applies setParameter() overrides onto a packed block. A subclass that overwrites
         * those fields after the base pack (StandardMaterial) must call it again.
         */
        void applyParameterOverrides(MaterialUniforms& uniforms) const;

        /**
         * The same overrides from any parameter map (a material's or a mesh instance's).
         * Colours are authored sRGB; also reads `material_diffuse`, `material_opacity`,
         * `material_gloss` (roughness = 1 - gloss) and `material_metalness`.
         */
        static void applyParameterOverrides(const ParameterMap& parameters, MaterialUniforms& uniforms);

        /// A fresh value of the uniformsVersion() counter, for other versioned material blocks.
        static uint64_t nextUniformsVersion();

        /**
         * A uniform block of the material's own, uploaded in place of MaterialUniforms at the
         * material slot; nullptr (the default) uses updateUniforms().
         */
        virtual const void* customUniformData(size_t& /*outSize*/) const { return nullptr; }
        /// Whether the material supplies a uniform block of its own.
        bool hasCustomUniformData() const
        {
            size_t size = 0;
            return customUniformData(size) != nullptr;
        }

        /// The textures this material binds, by slot (materialMapLanes.h).
        virtual void getTextureSlots(std::vector<TextureSlot>& slots) const;

        /**
         * Identity, not state: a per-process counter the sort key takes, so consecutive draws
         * of one material skip binding. A state hash could collide.
         */
        uint32_t id() const { return _id; }

        /**
         * An independent copy, with its own blend and depth state objects; textures stay
         * shared. A container's materials are shared by every instantiation.
         */
        virtual std::shared_ptr<Material> clone() const;

    protected:
        /// Duplicates the state objects a copy-construct would share; every clone() calls it.
        void detachSharedState();

    public:

    private:
        std::string _name;

        bool _transparent = false;
        static uint32_t _nextId;
        uint32_t _id = _nextId++;
        uint64_t _shaderVariantKey = 0;
        std::unordered_map<std::string, std::string> _shaderChunkOverrides;
        uint64_t _shaderChunksHash = 0;

        std::shared_ptr<Shader> _shaderOverride;
        std::shared_ptr<Shader> _depthShader;
        mutable std::array<ForwardShaderMemo, 2> _forwardShaderMemo;
        mutable uint8_t _forwardShaderMemoNext = 0;
        std::vector<std::shared_ptr<const void>> _retainedResources;

        std::shared_ptr<BlendState> _blendState;
        bool _alphaToCoverage = false;
        // drawBlendState()'s copy with alpha to coverage, and the state and key it was made from.
        mutable std::shared_ptr<BlendState> _coverageBlendState;
        mutable const BlendState* _coverageSource = nullptr;
        mutable uint32_t _coverageSourceKey = 0;
        mutable uint32_t _coverageSourceAttachments = 0;
        std::shared_ptr<DepthState> _depthState;
        CullMode _cullMode = CullMode::CULLFACE_BACK;

        Color _baseColorFactor = Color(1.0f, 1.0f, 1.0f, 1.0f);
        Texture* _baseColorTexture = nullptr;
        bool _hasBaseColorTexture = false;
        int _baseColorUvSet = 0;
        Texture* _normalTexture = nullptr;
        bool _hasNormalTexture = false;
        int _normalUvSet = 0;
        float _normalScale = 1.0f;
        float _metallicFactor = 0.0f;
        float _roughnessFactor = 1.0f;
        Texture* _metallicRoughnessTexture = nullptr;
        bool _hasMetallicRoughnessTexture = false;
        int _metallicRoughnessUvSet = 0;
        Texture* _occlusionTexture = nullptr;
        bool _hasOcclusionTexture = false;
        int _occlusionUvSet = 0;
        float _occlusionStrength = 1.0f;
        bool _occludeDirect = false;
        uint32_t _occludeSpecular = SPECOCC_AO;
        bool _useReflectionProbe = false;
        bool _probeVolume = false;
        bool _probeVolumeDebug = false;
        bool _probeVolumeLighting = false;
        float _occludeSpecularIntensity = 1.0f;
        Color _emissiveFactor = Color(0.0f, 0.0f, 0.0f, 1.0f);
        Texture* _emissiveTexture = nullptr;
        bool _hasEmissiveTexture = false;
        int _emissiveUvSet = 0;
        AlphaMode _alphaMode = AlphaMode::OPAQUE;
        float _alphaCutoff = 0.5f;
        bool _isSkybox = false;
        bool _pickPass = false;
        Color _pickColor = Color(0.0f, 0.0f, 0.0f, 1.0f);

        TextureTransform _baseColorTransform;
        TextureTransform _normalTransform;
        TextureTransform _metalRoughTransform;
        TextureTransform _occlusionTransform;
        TextureTransform _emissiveTransform;

        std::unordered_map<std::string, ParameterValue> _parameters;

        // See packedUniforms(); mutable so the const accessor can fill it.
        mutable MaterialUniforms _cachedUniforms{};
        mutable bool _uniformsDirty = true;
        mutable bool _lanesDirty = true;
        mutable MaterialMapLanes _cachedLanes{};
        uint64_t _uniformsVersion = nextUniformsVersion();
    };

    void setDefaultMaterial(const std::shared_ptr<GraphicsDevice>& device, const std::shared_ptr<Material>& material);
    std::shared_ptr<Material> getDefaultMaterial(const std::shared_ptr<GraphicsDevice>& device);
    /// Called by the engine that set the default material as it is destroyed.
    void releaseDefaultMaterial(GraphicsDevice* device);
}

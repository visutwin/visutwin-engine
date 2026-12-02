// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.10.2025
//
#pragma once
#include <algorithm>

#include "core/shape/boundingBox.h"
#include "material.h"

namespace visutwin::canvas
{
    class Texture;

    /**
     * @brief Full PBR material with metalness/roughness workflow and advanced surface features.
     * @ingroup group_scene_materials
     */
    class StandardMaterial : public Material
    {
    public:
        StandardMaterial();

        void reset();

        std::shared_ptr<Material> clone() const override;

        void updateUniforms(MaterialUniforms& uniforms) const override;
        void getTextureSlots(std::vector<TextureSlot>& slots) const override;

        // --- Diffuse ---
        const Color& diffuse() const { return _diffuse; }
        void setDiffuse(const Color& value) { _diffuse = value; markUniformsDirty(); }
        // Map setters write through to the base Material's slot, which a glTF material binds.
        Texture* diffuseMap() const { return _diffuseMap ? _diffuseMap : baseColorTexture(); }
        void setDiffuseMap(Texture* texture)
        {
            _diffuseMap = texture;
            _msdfMap = nullptr;   // one base slot: the last of the two setters wins
            setBaseColorTexture(texture);
            setHasBaseColorTexture(texture != nullptr);
            markUniformsDirty();
        }
        // --- Specular ---
        /// Specular-workflow colour, authored sRGB. Black (the default) means no specular at all.
        const Color& specular() const { return _specular; }
        void setSpecular(const Color& value) { _specular = value; markUniformsDirty(); }
        /// Metalness workflow: tint the non-metal F0 by `specular` (KHR_materials_specular).
        bool useMetalnessSpecularColor() const { return _useMetalnessSpecularColor; }
        void setUseMetalnessSpecularColor(const bool value) { _useMetalnessSpecularColor = value; markUniformsDirty(); }
        /// Scales the non-metal F0 in the metalness workflow.
        float specularityFactor() const { return _specularityFactor; }
        void setSpecularityFactor(const float value) { _specularityFactor = value; markUniformsDirty(); }
        // --- Metalness ---
        float metalness() const { return _metalness; }
        void setMetalness(const float value) { _metalness = value; markUniformsDirty(); }
        /// Default false: the specular workflow; `metalness` applies only once this is on.
        bool useMetalness() const { return _useMetalness; }
        void setUseMetalness(const bool value) { _useMetalness = value; markUniformsDirty(); }

        bool usesSpecularWorkflow() const { return !_useMetalness; }

        /// Whether any specular renders (VT_FEATURE_NO_SPECULAR otherwise). Not the same as a
        /// black F0, whose Fresnel still reflects at grazing angles.
        bool rendersSpecular() const
        {
            return _useMetalness || _specGlossMap != nullptr || _clearCoat > 0.0f || _planarReflectionMap != nullptr ||
                _specular.r > 0.0f || _specular.g > 0.0f || _specular.b > 0.0f;
        }
        Texture* metalnessMap() const { return _metalnessMap ? _metalnessMap : metallicRoughnessTexture(); }
        void setMetalnessMap(Texture* texture)
        {
            _metalnessMap = texture;
            setMetallicRoughnessTexture(texture);
            setHasMetallicRoughnessTexture(texture != nullptr);
            markUniformsDirty();
        }
        // --- Gloss / Roughness ---
        float gloss() const { return _gloss; }
        void setGloss(const float value) { _gloss = value; markUniformsDirty(); }
        bool glossInvert() const { return _glossInvert; }
        void setGlossInvert(const bool value) { _glossInvert = value; markUniformsDirty(); }
        // Refraction samples the scene colour grab: the camera must requestSceneColorMap(true).
        bool useDynamicRefraction() const { return _useDynamicRefraction; }
        void setUseDynamicRefraction(const bool value) { _useDynamicRefraction = value; markUniformsDirty(); }
        // Screen-space reflections: needs the camera's scene colour and depth maps, and a
        // transparent material so it draws after the grab.
        bool useScreenSpaceReflection() const { return _useSSR; }
        void setUseScreenSpaceReflection(const bool value) { _useSSR = value; markUniformsDirty(); }
        // Off, the material's variants leave the clustered decal loop out.
        bool receiveDecals() const { return _receiveDecals; }
        void setReceiveDecals(const bool value) { _receiveDecals = value; markUniformsDirty(); }
        // Partial opacity in the OPAQUE pass by discarding against a Bayer threshold; keep the
        // material non-transparent.
        DitherMode opacityDitherMode() const { return _opacityDitherMode; }
        void setOpacityDitherMode(const DitherMode value)
        {
            markUniformsDirty();
            _opacityDitherMode = value;
        }

        // Off, a blended surface keeps its highlights at any opacity (glass): the specular's
        // luminance is added to the alpha, which alphaFade then scales.
        bool opacityFadesSpecular() const { return _opacityFadesSpecular; }
        void setOpacityFadesSpecular(const bool value) { _opacityFadesSpecular = value; markUniformsDirty(); }
        float alphaFade() const { return _alphaFade; }
        void setAlphaFade(const float value) { _alphaFade = value; markUniformsDirty(); }

        bool opacityDither() const { return _opacityDitherMode != DitherMode::DITHER_NONE; }
        void setOpacityDither(const bool value)
        {
            markUniformsDirty();
            setOpacityDitherMode(value ? DitherMode::DITHER_BAYER8 : DitherMode::DITHER_NONE);
        }

        // Decouples the dither density from the opacity, which then drives only the blend.
        static constexpr float ALPHA_DITHER_UNSET = -1.0f;
        float alphaDither() const { return _alphaDither; }
        void setAlphaDither(const float value) { _alphaDither = std::max(value, 0.0f); markUniformsDirty(); }
        void clearAlphaDither() { _alphaDither = ALPHA_DITHER_UNSET; markUniformsDirty(); }
        bool hasAlphaDither() const { return _alphaDither >= 0.0f; }

        // Dithers the shadow pass, independently of opacityDitherMode.
        DitherMode opacityShadowDitherMode() const { return _opacityShadowDitherMode; }
        void setOpacityShadowDitherMode(const DitherMode value)
        {
            markUniformsDirty();
            _opacityShadowDitherMode = value;
        }

        Texture* glossMap() const { return _glossMap; }
        void setGlossMap(Texture* texture) { _glossMap = texture; markUniformsDirty(); }

        MapChannel glossMapChannel() const { return _glossMapChannel; }
        void setGlossMapChannel(const MapChannel value) { _glossMapChannel = value; markUniformsDirty(); }

        Texture* thicknessMap() const { return _thicknessMap; }
        void setThicknessMap(Texture* texture) { _thicknessMap = texture; markUniformsDirty(); }
        MapChannel thicknessMapChannel() const { return _thicknessMapChannel; }
        void setThicknessMapChannel(const MapChannel value) { _thicknessMapChannel = value; markUniformsDirty(); }

        Texture* refractionMap() const { return _refractionMap; }
        void setRefractionMap(Texture* texture) { _refractionMap = texture; markUniformsDirty(); }
        MapChannel refractionMapChannel() const { return _refractionMapChannel; }
        void setRefractionMapChannel(const MapChannel value) { _refractionMapChannel = value; markUniformsDirty(); }
        // --- Emissive ---
        /// Tint of the AMBIENT diffuse only, authored sRGB. Not applied to a lightmap.
        const Color& ambient() const { return _ambient; }
        void setAmbient(const Color& value) { _ambient = value; markUniformsDirty(); }

        // --- MSDF text ---
        /// An MSDF atlas page, in the base colour slot (VT_FEATURE_MSDF). Replaces any diffuse
        /// map, and vice versa.
        Texture* msdfMap() const { return _msdfMap; }
        void setMsdfMap(Texture* texture)
        {
            _msdfMap = texture;
            _diffuseMap = nullptr;
            setBaseColorTexture(texture);
            setHasBaseColorTexture(texture != nullptr);
            markUniformsDirty();
        }
        void setMsdfFont(const float pxRange, const float intensity)
        {
            _msdfPxRange = pxRange;
            _msdfIntensity = intensity;
            markUniformsDirty();
        }
        /// Colour (sRGB, straight alpha) and shader thickness (element thickness x 0.2).
        void setMsdfOutline(const Color& color, const float thickness)
        {
            _msdfOutlineColor = color;
            _msdfOutlineThickness = thickness;
            markUniformsDirty();
        }
        /// Colour (sRGB, straight alpha) and offset in atlas UV.
        void setMsdfShadow(const Color& color, const Vector2& uvOffset)
        {
            _msdfShadowColor = color;
            _msdfShadowOffset = uvOffset;
            markUniformsDirty();
        }

        const Color& emissive() const { return _emissive; }
        void setEmissive(const Color& value) { _emissive = value; markUniformsDirty(); }
        float emissiveIntensity() const { return _emissiveIntensity; }
        void setEmissiveIntensity(const float value) { _emissiveIntensity = value; markUniformsDirty(); }
        Texture* emissiveMap() const { return _emissiveMap ? _emissiveMap : emissiveTexture(); }
        void setEmissiveMap(Texture* texture)
        {
            _emissiveMap = texture;
            setEmissiveTexture(texture);
            setHasEmissiveTexture(texture != nullptr);
            markUniformsDirty();
        }
        // --- Vertex color routing ---
        // Vertex colours modulate diffuse by default; route them to emissive for additive
        // stamps on an unlit, black-diffuse material.
        bool diffuseVertexColor() const { return _diffuseVertexColor; }
        void setDiffuseVertexColor(const bool value) { _diffuseVertexColor = value; markUniformsDirty(); }
        bool emissiveVertexColor() const { return _emissiveVertexColor; }
        void setEmissiveVertexColor(const bool value) { _emissiveVertexColor = value; markUniformsDirty(); }
        /// Vertex colours are linear by default; set for gamma-encoded ones
        /// (VT_FEATURE_VERTEX_COLOR_GAMMA).
        bool vertexColorGamma() const { return _vertexColorGamma; }
        void setVertexColorGamma(const bool value) { _vertexColorGamma = value; markUniformsDirty(); }
        // --- Normal ---
        Texture* normalMap() const { return _normalMap ? _normalMap : normalTexture(); }
        void setNormalMap(Texture* texture)
        {
            _normalMap = texture;
            setNormalTexture(texture);
            setHasNormalTexture(texture != nullptr);
            markUniformsDirty();
        }
        float bumpiness() const { return _bumpiness; }
        void setBumpiness(const float value) { _bumpiness = value; markUniformsDirty(); }
        // --- Opacity ---
        float opacity() const { return _opacity; }
        void setOpacity(const float value) { _opacity = value; markUniformsDirty(); }
        Texture* opacityMap() const { return _opacityMap; }
        void setOpacityMap(Texture* texture) { _opacityMap = texture; markUniformsDirty(); }
        MapChannel opacityMapChannel() const { return _opacityMapChannel; }
        void setOpacityMapChannel(const MapChannel value) { _opacityMapChannel = value; markUniformsDirty(); }
        // --- Height / Parallax ---
        Texture* heightMap() const { return _heightMap; }
        void setHeightMap(Texture* texture) { _heightMap = texture; markUniformsDirty(); }
        /** Baked lightmap sampled at UV1 and added to indirect diffuse. */
        Texture* lightMap() const { return _lightMap; }
        void setLightMap(Texture* texture) { _lightMap = texture; markUniformsDirty(); }
        float heightMapFactor() const { return _heightMapFactor; }
        void setHeightMapFactor(const float value) { _heightMapFactor = value; markUniformsDirty(); }
        /// The height-map value at the geometry's level; 0.5 pivots the relief around mid-grey.
        float heightMapBase() const { return _heightMapBase; }
        void setHeightMapBase(const float value) { _heightMapBase = value; markUniformsDirty(); }
        /// Parallax self-shadowing strength, 0..1. Costs a second march per fragment.
        float heightMapShadow() const { return _heightMapShadow; }
        void setHeightMapShadow(const float value) { _heightMapShadow = value; markUniformsDirty(); }
        ParallaxMode parallaxMode() const { return _parallaxMode; }
        void setParallaxMode(const ParallaxMode value) { _parallaxMode = value; markUniformsDirty(); }
        /// The most taps the OCCLUSION march takes.
        float parallaxSamples() const { return _parallaxSamples; }
        void setParallaxSamples(const float value) { _parallaxSamples = value; markUniformsDirty(); }
        /// GGX direct specular (VT_FEATURE_GGX_SPECULAR); off, a normalised Blinn-Phong lobe.
        /// Anisotropy needs it on.
        bool enableGGXSpecular() const { return _enableGGXSpecular; }
        void setEnableGGXSpecular(const bool value) { _enableGGXSpecular = value; markUniformsDirty(); }
        // --- Anisotropy ---
        /// Read only with enableGGXSpecular on.
        float anisotropy() const { return _anisotropy; }
        void setAnisotropy(const float value) { _anisotropy = value; markUniformsDirty(); }
        /// Degrees from the tangent toward the bitangent. A negative `anisotropy` adds 90.
        float anisotropyRotation() const { return _anisotropyRotation; }
        void setAnisotropyRotation(const float degrees) { _anisotropyRotation = degrees; markUniformsDirty(); }
        /// rg the tangent-space direction, b scales the strength, on UV set `anisotropyMapUv`.
        /// DEVIATION: no transform of its own.
        Texture* anisotropyMap() const { return _anisotropyMap; }
        void setAnisotropyMap(Texture* texture) { _anisotropyMap = texture; markUniformsDirty(); }
        int anisotropyMapUv() const { return _anisotropyMapUv; }
        void setAnisotropyMapUv(const int uv) { _anisotropyMapUv = uv; markUniformsDirty(); }
        /// KHR_materials_specular's maps, on the non-metal F0 only. The colour map applies only
        /// under setUseMetalnessSpecularColor(true). DEVIATION: no transforms of their own.
        Texture* specularColorMap() const { return _specularColorMap; }
        void setSpecularColorMap(Texture* texture) { _specularColorMap = texture; markUniformsDirty(); }
        int specularColorMapUv() const { return _specularColorMapUv; }
        void setSpecularColorMapUv(const int uv) { _specularColorMapUv = uv; markUniformsDirty(); }
        Texture* specularityFactorMap() const { return _specularityFactorMap; }
        void setSpecularityFactorMap(Texture* texture) { _specularityFactorMap = texture; markUniformsDirty(); }
        int specularityFactorMapUv() const { return _specularityFactorMapUv; }
        void setSpecularityFactorMapUv(const int uv) { _specularityFactorMapUv = uv; markUniformsDirty(); }
        /// Replaces the scene's environment for this material, without the scene's skybox
        /// intensity and rotation. Borrowed: must outlive the material.
        Texture* envAtlas() const { return _envAtlas; }
        void setEnvAtlas(Texture* texture) { _envAtlas = texture; markUniformsDirty(); }
        /// Replaces the environment reflections (not the ambient); read through
        /// setPlanarReflectionMatrix, at a mip by roughness, so mipmap it. A float texture is read
        /// linear, an 8-bit one gamma. Borrowed: must outlive the material.
        Texture* planarReflectionMap() const { return _planarReflectionMap; }
        void setPlanarReflectionMap(Texture* texture) { _planarReflectionMap = texture; markUniformsDirty(); }
        const Matrix4& planarReflectionMatrix() const { return _planarReflectionMatrix; }
        void setPlanarReflectionMatrix(const Matrix4& matrix) { _planarReflectionMatrix = matrix; markUniformsDirty(); }
        /// Box projection (CUBEPROJ_BOX) of the environment reflections onto a world box.
        CubeProjection cubeMapProjection() const { return _cubeMapProjection; }
        void setCubeMapProjection(const CubeProjection value) { _cubeMapProjection = value; markUniformsDirty(); }
        const BoundingBox& cubeMapProjectionBox() const { return _cubeMapProjectionBox; }
        void setCubeMapProjectionBox(const BoundingBox& box) { _cubeMapProjectionBox = box; markUniformsDirty(); }
        float reflectivity() const { return _reflectivity; }
        void setReflectivity(const float value) { _reflectivity = value; markUniformsDirty(); }
        /// The meshes carry their own tangents (glTF TANGENT): anisotropy then uses the tangent
        /// frame instead of the object-space one.
        bool meshTangents() const { return _meshTangents; }
        void setMeshTangents(const bool value) { _meshTangents = value; markUniformsDirty(); }
        // --- Transmission / Refraction ---
        float transmissionFactor() const { return _transmissionFactor; }
        void setTransmissionFactor(const float value) { _transmissionFactor = value; markUniformsDirty(); }
        // DEVIATION: an index of refraction, where upstream stores eta = 1 / IOR.
        float refractionIndex() const { return _refractionIndex; }
        void setRefractionIndex(const float value) { _refractionIndex = value; markUniformsDirty(); }
        float thickness() const { return _thickness; }
        void setThickness(const float value) { _thickness = value; markUniformsDirty(); }
        // KHR_materials_volume Beer-law attenuation; distance 0 disables it.
        const Color& attenuationColor() const { return _attenuationColor; }
        void setAttenuationColor(const Color& value) { _attenuationColor = value; markUniformsDirty(); }
        float attenuationDistance() const { return _attenuationDistance; }
        void setAttenuationDistance(const float value) { _attenuationDistance = value; markUniformsDirty(); }
        // KHR_materials_dispersion: per-channel IOR spread (0 off), dynamic refraction only.
        float dispersion() const { return _dispersion; }
        void setDispersion(const float value) { _dispersion = value; markUniformsDirty(); }
        // --- Ambient Occlusion ---
        // One slot and feature with the base Material's occlusion texture (written through).
        Texture* aoMap() const { return _aoMap ? _aoMap : occlusionTexture(); }
        void setAoMap(Texture* texture)
        {
            _aoMap = texture;
            setOcclusionTexture(texture);
            setHasOcclusionTexture(texture != nullptr);
            markUniformsDirty();
        }
        // --- Texture Transforms ---
        const Vector2& diffuseMapTiling() const { return _diffuseMapTiling; }
        void setDiffuseMapTiling(const Vector2& v) { _diffuseMapTiling = v; markUniformsDirty(); }
        const Vector2& diffuseMapOffset() const { return _diffuseMapOffset; }
        void setDiffuseMapOffset(const Vector2& v) { _diffuseMapOffset = v; markUniformsDirty(); }
        float diffuseMapRotation() const { return _diffuseMapRotation; }
        void setDiffuseMapRotation(float deg) { _diffuseMapRotation = deg; markUniformsDirty(); }
        const Vector2& normalMapTiling() const { return _normalMapTiling; }
        void setNormalMapTiling(const Vector2& v) { _normalMapTiling = v; markUniformsDirty(); }
        const Vector2& normalMapOffset() const { return _normalMapOffset; }
        void setNormalMapOffset(const Vector2& v) { _normalMapOffset = v; markUniformsDirty(); }
        float normalMapRotation() const { return _normalMapRotation; }
        void setNormalMapRotation(float deg) { _normalMapRotation = deg; markUniformsDirty(); }
        const Vector2& metalnessMapTiling() const { return _metalnessMapTiling; }
        void setMetalnessMapTiling(const Vector2& v) { _metalnessMapTiling = v; markUniformsDirty(); }
        const Vector2& metalnessMapOffset() const { return _metalnessMapOffset; }
        void setMetalnessMapOffset(const Vector2& v) { _metalnessMapOffset = v; markUniformsDirty(); }
        float metalnessMapRotation() const { return _metalnessMapRotation; }
        void setMetalnessMapRotation(float deg) { _metalnessMapRotation = deg; markUniformsDirty(); }
        const Vector2& glossMapTiling() const { return _glossMapTiling; }
        void setGlossMapTiling(const Vector2& v) { _glossMapTiling = v; markUniformsDirty(); }
        const Vector2& glossMapOffset() const { return _glossMapOffset; }
        void setGlossMapOffset(const Vector2& v) { _glossMapOffset = v; markUniformsDirty(); }
        float glossMapRotation() const { return _glossMapRotation; }
        void setGlossMapRotation(float deg) { _glossMapRotation = deg; markUniformsDirty(); }
        const Vector2& aoMapTiling() const { return _aoMapTiling; }
        void setAoMapTiling(const Vector2& v) { _aoMapTiling = v; markUniformsDirty(); }
        const Vector2& aoMapOffset() const { return _aoMapOffset; }
        void setAoMapOffset(const Vector2& v) { _aoMapOffset = v; markUniformsDirty(); }
        float aoMapRotation() const { return _aoMapRotation; }
        void setAoMapRotation(float deg) { _aoMapRotation = deg; markUniformsDirty(); }
        const Vector2& emissiveMapTiling() const { return _emissiveMapTiling; }
        void setEmissiveMapTiling(const Vector2& v) { _emissiveMapTiling = v; markUniformsDirty(); }
        const Vector2& emissiveMapOffset() const { return _emissiveMapOffset; }
        void setEmissiveMapOffset(const Vector2& v) { _emissiveMapOffset = v; markUniformsDirty(); }
        float emissiveMapRotation() const { return _emissiveMapRotation; }
        void setEmissiveMapRotation(float deg) { _emissiveMapRotation = deg; markUniformsDirty(); }
        const Vector2& opacityMapTiling() const { return _opacityMapTiling; }
        void setOpacityMapTiling(const Vector2& v) { _opacityMapTiling = v; markUniformsDirty(); }
        const Vector2& opacityMapOffset() const { return _opacityMapOffset; }
        void setOpacityMapOffset(const Vector2& v) { _opacityMapOffset = v; markUniformsDirty(); }
        float opacityMapRotation() const { return _opacityMapRotation; }
        void setOpacityMapRotation(float deg) { _opacityMapRotation = deg; markUniformsDirty(); }
        // --- Rendering flags ---
        bool useFog() const { return _useFog; }
        void setUseFog(const bool value) { _useFog = value; markUniformsDirty(); }
        /// Off: rendered as TONEMAP_NONE (no curve, no exposure), gamma still applied.
        bool useTonemap() const { return _useTonemap; }
        void setUseTonemap(const bool value) { _useTonemap = value; markUniformsDirty(); }
        /// Off: no direct lights (VT_FEATURE_NO_LIGHTS); ambient, reflections and fog still run.
        /// For no shading at all, see setUnlit.
        bool useLighting() const { return _useLighting; }
        void setUseLighting(const bool value) { _useLighting = value; markUniformsDirty(); }
        /// DEVIATION: base + emissive with no ambient, reflection or fog (VT_FEATURE_UNLIT), for
        /// UI, MSDF text, outlines and glTF unlit; upstream uses useLighting off and a black diffuse.
        bool unlit() const { return _unlit; }
        void setUnlit(const bool value) { _unlit = value; markUniformsDirty(); }
        bool useSkybox() const { return _useSkybox; }
        void setUseSkybox(const bool value) { _useSkybox = value; markUniformsDirty(); }
        bool twoSidedLighting() const { return _twoSidedLighting; }
        void setTwoSidedLighting(const bool value) { _twoSidedLighting = value; markUniformsDirty(); }
        // --- Planar Reflection ---
        // DEVIATION: a material property; upstream does planar reflection in a script.
        Texture* reflectionMap() const { return _reflectionMap; }
        void setReflectionMap(Texture* texture) { _reflectionMap = texture; markUniformsDirty(); }
        // --- Clearcoat ---
        // KHR_materials_clearcoat: a dielectric coat (F0 0.04) over the base.
        float clearCoat() const { return _clearCoat; }
        void setClearCoat(const float value) { _clearCoat = value; markUniformsDirty(); }
        float clearCoatGloss() const { return _clearCoatGloss; }
        void setClearCoatGloss(const float value) { _clearCoatGloss = value; markUniformsDirty(); }
        bool clearCoatGlossInvert() const { return _clearCoatGlossInvert; }
        void setClearCoatGlossInvert(const bool value) { _clearCoatGlossInvert = value; markUniformsDirty(); }
        float clearCoatBumpiness() const { return _clearCoatBumpiness; }
        void setClearCoatBumpiness(const float value) { _clearCoatBumpiness = value; markUniformsDirty(); }
        /// Default "g"; KHR_materials_clearcoat stores it in R.
        MapChannel clearCoatMapChannel() const { return _clearCoatMapChannel; }
        void setClearCoatMapChannel(const MapChannel value) { _clearCoatMapChannel = value; markUniformsDirty(); }
        MapChannel clearCoatGlossMapChannel() const { return _clearCoatGlossMapChannel; }
        void setClearCoatGlossMapChannel(const MapChannel value) { _clearCoatGlossMapChannel = value; markUniformsDirty(); }
        Texture* clearCoatMap() const { return _clearCoatMap; }
        void setClearCoatMap(Texture* texture) { _clearCoatMap = texture; markUniformsDirty(); }
        Texture* clearCoatGlossMap() const { return _clearCoatGlossMap; }
        void setClearCoatGlossMap(Texture* texture) { _clearCoatGlossMap = texture; markUniformsDirty(); }
        Texture* clearCoatNormalMap() const { return _clearCoatNormalMap; }
        void setClearCoatNormalMap(Texture* texture) { _clearCoatNormalMap = texture; markUniformsDirty(); }
        // --- Sheen (KHR_materials_sheen) ---
        // DEVIATION: colour + roughness, off while the colour is black; upstream has sheenGloss
        // and a useSheen flag.
        const Color& sheenColor() const { return _sheenColor; }
        void setSheenColor(const Color& value) { _sheenColor = value; markUniformsDirty(); }
        float sheenRoughness() const { return _sheenRoughness; }
        void setSheenRoughness(const float value) { _sheenRoughness = value; markUniformsDirty(); }
        // --- Iridescence (KHR_materials_iridescence) ---
        float iridescenceIntensity() const { return _iridescenceIntensity; }
        void setIridescenceIntensity(const float value) { _iridescenceIntensity = value; markUniformsDirty(); }
        // DEVIATION: an IOR (default 1.3), where upstream stores eta.
        float iridescenceIOR() const { return _iridescenceIOR; }
        void setIridescenceIOR(const float value) { _iridescenceIOR = value; markUniformsDirty(); }
        float iridescenceThicknessMax() const { return _iridescenceThicknessMax; }
        void setIridescenceThicknessMax(const float value) { _iridescenceThicknessMax = value; markUniformsDirty(); }
        /// The thickness (nm) a thickness map's 0 stands for.
        float iridescenceThicknessMin() const { return _iridescenceThicknessMin; }
        void setIridescenceThicknessMin(const float value) { _iridescenceThicknessMin = value; markUniformsDirty(); }
        /// Intensity map (r scales the intensity) and thickness map (g blends min to max), no
        /// transforms of their own.
        Texture* iridescenceMap() const { return _iridescenceMap; }
        void setIridescenceMap(Texture* texture) { _iridescenceMap = texture; markUniformsDirty(); }
        int iridescenceMapUv() const { return _iridescenceMapUv; }
        void setIridescenceMapUv(const int uv) { _iridescenceMapUv = uv; markUniformsDirty(); }
        Texture* iridescenceThicknessMap() const { return _iridescenceThicknessMap; }
        void setIridescenceThicknessMap(Texture* texture) { _iridescenceThicknessMap = texture; markUniformsDirty(); }
        int iridescenceThicknessMapUv() const { return _iridescenceThicknessMapUv; }
        void setIridescenceThicknessMapUv(const int uv) { _iridescenceThicknessMapUv = uv; markUniformsDirty(); }
        // --- Diffuse transmission (KHR_materials_diffuse_transmission) ---
        // Fraction of the diffuse light passing through the surface; 0 compiles it out.
        float diffuseTransmission() const { return _diffuseTransmission; }
        void setDiffuseTransmission(const float value) { _diffuseTransmission = value; markUniformsDirty(); }
        /// Authored in gamma space.
        const Color& diffuseTransmissionColor() const { return _diffuseTransmissionColor; }
        void setDiffuseTransmissionColor(const Color& value) { _diffuseTransmissionColor = value; markUniformsDirty(); }
        /// DEVIATION: neither map has a transform of its own.
        Texture* diffuseTransmissionMap() const { return _diffuseTransmissionMap; }
        void setDiffuseTransmissionMap(Texture* texture) { _diffuseTransmissionMap = texture; markUniformsDirty(); }
        MapChannel diffuseTransmissionMapChannel() const { return _diffuseTransmissionMapChannel; }
        void setDiffuseTransmissionMapChannel(const MapChannel value) { _diffuseTransmissionMapChannel = value; markUniformsDirty(); }
        int diffuseTransmissionMapUv() const { return _diffuseTransmissionMapUv; }
        void setDiffuseTransmissionMapUv(const int uv) { _diffuseTransmissionMapUv = uv; markUniformsDirty(); }
        Texture* diffuseTransmissionColorMap() const { return _diffuseTransmissionColorMap; }
        void setDiffuseTransmissionColorMap(Texture* texture) { _diffuseTransmissionColorMap = texture; markUniformsDirty(); }
        int diffuseTransmissionColorMapUv() const { return _diffuseTransmissionColorMapUv; }
        void setDiffuseTransmissionColorMapUv(const int uv) { _diffuseTransmissionColorMapUv = uv; markUniformsDirty(); }
        // --- Spec-Gloss map (KHR_materials_pbrSpecularGlossiness) ---
        // Adds rgb = specular colour (sRGB), a = gloss to the specular workflow, on the
        // metal-rough slot (3).
        Texture* specGlossMap() const { return _specGlossMap; }
        void setSpecGlossMap(Texture* texture) { _specGlossMap = texture; markUniformsDirty(); }
        // --- Detail Normals ---
        float detailNormalScale() const { return _detailNormalScale; }
        void setDetailNormalScale(const float value) { _detailNormalScale = value; markUniformsDirty(); }
        Texture* detailNormalMap() const { return _detailNormalMap; }
        void setDetailNormalMap(Texture* texture) { _detailNormalMap = texture; markUniformsDirty(); }
        const TextureTransform& detailNormalTransform() const { return _detailNormalTransform; }
        void setDetailNormalTransform(const TextureTransform& t) { _detailNormalTransform = t; markUniformsDirty(); }
        // --- Displacement ---
        float displacementScale() const { return _displacementScale; }
        void setDisplacementScale(const float value) { _displacementScale = value; markUniformsDirty(); }
        float displacementBias() const { return _displacementBias; }
        void setDisplacementBias(const float value) { _displacementBias = value; markUniformsDirty(); }
        Texture* displacementMap() const { return _displacementMap; }
        void setDisplacementMap(Texture* texture) { _displacementMap = texture; markUniformsDirty(); }
        // --- Oren-Nayar ---
        bool useOrenNayar() const { return _useOrenNayar; }
        void setUseOrenNayar(const bool value) { _useOrenNayar = value; markUniformsDirty(); }
        // Accumulates shadow factors and outputs them by multiplicative blending.
        bool shadowCatcher() const { return _shadowCatcher; }
        void setShadowCatcher(const bool value) { _shadowCatcher = value; markUniformsDirty(); }
    private:
        // updateUniforms' groups, in packing order.
        void packMapTransforms(MaterialUniforms& uniforms) const;
        void packSurface(MaterialUniforms& uniforms) const;
        void packEmissiveAndAmbient(MaterialUniforms& uniforms) const;
        void packMsdf(MaterialUniforms& uniforms) const;
        void packAnisotropy(MaterialUniforms& uniforms) const;
        void packMetalnessSpecular(MaterialUniforms& uniforms) const;
        void packTransmission(MaterialUniforms& uniforms) const;
        void packLayers(MaterialUniforms& uniforms) const;
        void packFlags(MaterialUniforms& uniforms) const;

        Color _diffuse = Color(1.0f, 1.0f, 1.0f, 1.0f);
        Texture* _diffuseMap = nullptr;

        Color _specular = Color(0.0f, 0.0f, 0.0f, 1.0f);

        float _metalness = 1.0f;
        bool _useMetalness = false;
        Texture* _metalnessMap = nullptr;

        float _gloss = 0.25f;
        bool _glossInvert = false;
        bool _useDynamicRefraction = false;
        bool _useSSR = false;
        bool _receiveDecals = true;
        DitherMode _opacityDitherMode = DitherMode::DITHER_NONE;
        DitherMode _opacityShadowDitherMode = DitherMode::DITHER_NONE;
        float _alphaDither = ALPHA_DITHER_UNSET;
        Texture* _glossMap = nullptr;
        MapChannel _glossMapChannel = MapChannel::MAP_CHANNEL_G;
        Texture* _thicknessMap = nullptr;
        MapChannel _thicknessMapChannel = MapChannel::MAP_CHANNEL_G;
        Texture* _refractionMap = nullptr;
        MapChannel _refractionMapChannel = MapChannel::MAP_CHANNEL_G;

        Color _ambient = Color(1.0f, 1.0f, 1.0f, 1.0f);
        Texture* _msdfMap = nullptr;
        float _msdfPxRange = 2.0f;
        float _msdfIntensity = 0.0f;
        Color _msdfOutlineColor = Color(0.0f, 0.0f, 0.0f, 1.0f);
        float _msdfOutlineThickness = 0.0f;
        Color _msdfShadowColor = Color(0.0f, 0.0f, 0.0f, 1.0f);
        Vector2 _msdfShadowOffset = Vector2(0.0f, 0.0f);

        Color _emissive = Color(0.0f, 0.0f, 0.0f, 1.0f);
        float _emissiveIntensity = 1.0f;
        bool _diffuseVertexColor = true;
        bool _emissiveVertexColor = false;
        Texture* _emissiveMap = nullptr;

        Texture* _normalMap = nullptr;
        float _bumpiness = 1.0f;

        float _opacity = 1.0f;
        Texture* _opacityMap = nullptr;
        MapChannel _opacityMapChannel = MapChannel::MAP_CHANNEL_A;

        Texture* _heightMap = nullptr;
        Texture* _lightMap = nullptr;
        float _heightMapFactor = 1.0f;
        float _heightMapBase = 0.5f;
        float _heightMapShadow = 0.0f;
        ParallaxMode _parallaxMode = ParallaxMode::PARALLAX_OFFSET;
        float _parallaxSamples = 16.0f;

        float _anisotropy = 0.0f;
        Texture* _anisotropyMap = nullptr;
        int _anisotropyMapUv = 0;
        Texture* _specularColorMap = nullptr;
        int _specularColorMapUv = 0;
        Texture* _specularityFactorMap = nullptr;
        int _specularityFactorMapUv = 0;
        Texture* _envAtlas = nullptr;
        Texture* _planarReflectionMap = nullptr;
        Matrix4 _planarReflectionMatrix = Matrix4::identity();
        CubeProjection _cubeMapProjection = CUBEPROJ_NONE;
        BoundingBox _cubeMapProjectionBox;
        float _reflectivity = 1.0f;
        bool _meshTangents = false;
        float _anisotropyRotation = 0.0f;
        bool _enableGGXSpecular = false;
        bool _useMetalnessSpecularColor = false;
        float _specularityFactor = 1.0f;

        float _transmissionFactor = 0.0f;
        float _refractionIndex = 1.5f;
        float _thickness = 0.0f;
        Color _attenuationColor{1.0f, 1.0f, 1.0f, 1.0f};
        float _attenuationDistance = 0.0f;
        float _dispersion = 0.0f;

        Texture* _aoMap = nullptr;

        // Per-map texture transforms.
        Vector2 _diffuseMapTiling{1.0f, 1.0f};
        Vector2 _diffuseMapOffset{0.0f, 0.0f};
        float _diffuseMapRotation = 0.0f;

        Vector2 _normalMapTiling{1.0f, 1.0f};
        Vector2 _normalMapOffset{0.0f, 0.0f};
        float _normalMapRotation = 0.0f;

        Vector2 _metalnessMapTiling{1.0f, 1.0f};
        Vector2 _metalnessMapOffset{0.0f, 0.0f};
        float _metalnessMapRotation = 0.0f;
        Vector2 _glossMapTiling{1.0f, 1.0f};
        Vector2 _glossMapOffset{0.0f, 0.0f};
        float _glossMapRotation = 0.0f;

        Vector2 _aoMapTiling{1.0f, 1.0f};
        Vector2 _aoMapOffset{0.0f, 0.0f};
        float _aoMapRotation = 0.0f;

        Vector2 _emissiveMapTiling{1.0f, 1.0f};
        Vector2 _emissiveMapOffset{0.0f, 0.0f};
        float _emissiveMapRotation = 0.0f;

        Vector2 _opacityMapTiling{1.0f, 1.0f};
        Vector2 _opacityMapOffset{0.0f, 0.0f};
        float _opacityMapRotation = 0.0f;

        Texture* _reflectionMap = nullptr;

        float _clearCoat = 0.0f;
        float _clearCoatGloss = 1.0f;
        bool _clearCoatGlossInvert = false;
        float _clearCoatBumpiness = 1.0f;
        Texture* _clearCoatMap = nullptr;
        Texture* _clearCoatGlossMap = nullptr;
        Texture* _clearCoatNormalMap = nullptr;
        MapChannel _clearCoatMapChannel = MapChannel::MAP_CHANNEL_G;
        MapChannel _clearCoatGlossMapChannel = MapChannel::MAP_CHANNEL_G;

        Color _sheenColor = Color(0.0f, 0.0f, 0.0f, 1.0f);
        float _sheenRoughness = 0.0f;

        float _iridescenceIntensity = 0.0f;
        float _iridescenceIOR = 1.3f;
        float _iridescenceThicknessMax = 0.0f;
        float _iridescenceThicknessMin = 0.0f;
        Texture* _iridescenceMap = nullptr;
        int _iridescenceMapUv = 0;
        Texture* _iridescenceThicknessMap = nullptr;
        int _iridescenceThicknessMapUv = 0;

        float _diffuseTransmission = 0.0f;
        Color _diffuseTransmissionColor = Color(1.0f, 1.0f, 1.0f, 1.0f);
        Texture* _diffuseTransmissionMap = nullptr;
        MapChannel _diffuseTransmissionMapChannel = MapChannel::MAP_CHANNEL_G;
        int _diffuseTransmissionMapUv = 0;
        Texture* _diffuseTransmissionColorMap = nullptr;
        int _diffuseTransmissionColorMapUv = 0;

        Texture* _specGlossMap = nullptr;

        float _detailNormalScale = 1.0f;
        Texture* _detailNormalMap = nullptr;
        TextureTransform _detailNormalTransform;

        float _displacementScale = 0.0f;
        float _displacementBias = 0.5f;
        Texture* _displacementMap = nullptr;

        bool _useOrenNayar = false;

        bool _useFog = true;
        bool _useTonemap = true;
        bool _useLighting = true;
        bool _unlit = false;
        bool _vertexColorGamma = false;
        bool _opacityFadesSpecular = true;
        float _alphaFade = 1.0f;
        bool _useSkybox = true;
        bool _twoSidedLighting = false;
        bool _shadowCatcher = false;

    };
}

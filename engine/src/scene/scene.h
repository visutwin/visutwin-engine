// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <array>
#include <memory>
#include <vector>

#include "atmosphere.h"
#include "composition/layerComposition.h"
#include "core/math/quaternion.h"
#include "immediate/immediate.h"
#include "lighting/lightingParams.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/texture.h"
#include "scene/constants.h"
#include "skybox/sky.h"

namespace visutwin::canvas
{
    class Camera;
    class Material;
    class ComponentRegistry;

    /**
     * @brief Container for the scene graph, lighting environment, fog, skybox, and layer composition.
     * @ingroup group_scene_renderer
     */
    class Scene : public EventHandler
    {
    public:
        static constexpr const char* EVENT_SETLAYERS = "set:layers";

        Scene(const std::shared_ptr<GraphicsDevice>& graphicsDevice);
        ~Scene() = default;

        bool clusteredLightingEnabled() const { return _clusteredLightingEnabled; }
        void setClusteredLightingEnabled(bool value) { _clusteredLightingEnabled = value; }

        const LightingParams& lighting() const { return _lighting; }
        /// Mutable; read once per frame by the renderer.
        LightingParams& lighting() { return _lighting; }
        const std::shared_ptr<LayerComposition>& layers() const { return _layers; }
        const Color& ambientLight() const { return _ambientLight; }
        const FogParams& fog() const { return _fog; }

        void setAmbientLight(float r, float g, float b) { _ambientLight = Color(r, g, b); }

        /** Ambient SH probes (9 premultiplied irradiance coefficients): replace the ambient
         *  diffuse only; the env atlas still supplies specular. */
        void setAmbientSH(const std::array<Vector3, 9>& coefficients)
        {
            _ambientSH = coefficients;
            _hasAmbientSH = true;
        }
        void clearAmbientSH() { _hasAmbientSH = false; }
        bool hasAmbientSH() const { return _hasAmbientSH; }
        const std::array<Vector3, 9>& ambientSH() const { return _ambientSH; }

        void setSkyboxMip(int value);
        int skyboxMip() const { return _skyboxMip; }

        void setLayers(const std::shared_ptr<LayerComposition>& layers);

        /// The engine's components this scene renders; null for a scene no engine owns.
        ComponentRegistry* componentRegistry() const { return _componentRegistry; }
        void setComponentRegistry(ComponentRegistry* registry);

        /// One-frame debug lines (WireRenderer draws through it); see Immediate.
        Immediate* immediate() const { return _immediate.get(); }

        /// A line for this frame only (Immediate layer by default); colours gamma encoded.
        void drawLine(const Vector3& start, const Vector3& end, const Color& color = Color(1.0f, 1.0f, 1.0f, 1.0f),
            const bool depthTest = true, const int layerId = LAYERID_IMMEDIATE)
        {
            _immediate->drawLine(start, end, color, depthTest, layerId);
        }
        /// Separate segments from pairs of points, a colour per point, for this frame only.
        void drawLines(const std::vector<Vector3>& positions, const std::vector<Color>& colors,
            const bool depthTest = true, const int layerId = LAYERID_IMMEDIATE)
        {
            _immediate->drawLines(positions, colors, depthTest, layerId);
        }

        void setSkyboxIntensity(float value);
        float skyboxIntensity() const { return _skyboxIntensity; }

        /// Rotates the skybox and the environment lighting read from it (atlas, SH probes); not
        /// the atmosphere or reflection probes, which capture the actual scene.
        const Quaternion& skyboxRotation() const { return _skyboxRotation; }
        void setSkyboxRotation(const Quaternion& value) { _skyboxRotation = value; }

        /// Scene-wide inputs for an application's forward chunk overrides: `lighting.userData[index]`
        /// and `userMap`. The texture is borrowed; clear it before it goes away.
        void setUserShaderData(const int index, const Vector4& value)
        {
            if (index >= 0 && index < UserShaderData::kVectors) {
                value.store(&_userShaderData.values[index * 4]);
            }
        }
        void setUserShaderTexture(Texture* texture) { _userShaderData.texture = texture; }
        const UserShaderData& userShaderData() const { return _userShaderData; }

        /// Lights shine with their luminance, and each camera's physical exposure replaces the
        /// scene exposure.
        void setPhysicalUnits(const bool value) { _physicalUnits = value; }
        bool physicalUnits() const { return _physicalUnits; }

        void setExposure(float value) { _exposure = value; }
        float exposure() const { return _exposure; }

        /// The camera's exposure: physical or scene, times its exposureScale. Every pass reads
        /// exposure through this.
        float exposureFor(const Camera* camera) const;

        /// The camera's own fog when it has one, else the scene's.
        const FogParams& fogFor(const Camera* camera) const;

        void setSkyType(int value);
        int skyType() const { return _skyType; }

        void setEnvAtlas(Texture* value);
        Texture* envAtlas() const { return _envAtlas; }
        Sky* sky() const { return _sky.get(); }

        // Cubemap drawn as the sky; the env atlas is what lights.
        void setSkybox(Texture* value);
        Texture* skybox() const { return _skyboxCubeMap; }

        /// Draws the sky in place of the skybox or environment, as it is (shader, uniforms, state;
        /// setIsSkybox(true) to follow the camera). The vertex stage gets the view ray as the
        /// mesh-space position. Null restores the engine's sky.
        void setSkyMaterial(const std::shared_ptr<Material>& material);
        const std::shared_ptr<Material>& skyMaterial() const { return _skyMaterial; }

        // Local reflection probe for specular IBL, box-projected against a world box when
        // `boxProjection`, else treated as infinitely far.
        void setReflectionProbe(Texture* cubemap, const Vector3& position,
            const Vector3& boxMin, const Vector3& boxMax, bool boxProjection = true,
            float intensity = 1.0f);
        void clearReflectionProbe() { _reflectionProbeCube = nullptr; }
        Texture* reflectionProbe() const { return _reflectionProbeCube; }
        const Vector3& reflectionProbePosition() const { return _reflectionProbePos; }
        const Vector3& reflectionProbeBoxMin() const { return _reflectionProbeBoxMin; }
        const Vector3& reflectionProbeBoxMax() const { return _reflectionProbeBoxMax; }
        bool reflectionProbeBoxProjection() const { return _reflectionProbeBoxProjection; }
        float reflectionProbeIntensity() const { return _reflectionProbeIntensity; }

        void setToneMapping(int value) { _toneMapping = value; }
        int toneMapping() const { return _toneMapping; }

        bool debugNormalMapsEnabled() const { return _debugNormalMapsEnabled; }
        void setDebugNormalMapsEnabled(const bool enabled) { _debugNormalMapsEnabled = enabled; }
        void setFogEnabled(const bool enabled) { _fog.enabled = enabled; }
        void setFogColor(const Color& color) { _fog.color = color; }
        void setFogLinear(const float start, const float end)
        {
            _fog.start = start;
            _fog.end = end;
        }
        void setFogDensity(const float density) { _fog.density = density; }
        /// LINEAR reads start/end, EXP and EXP2 read density.
        [[nodiscard]] FogType fogType() const { return _fog.type; }
        void setFogType(const FogType type) { _fog.type = type; }

        /// Generates an environment atlas from prefiltered cubemaps.
        void setPrefilteredCubemaps(const std::vector<Texture*>& cubemaps);

        // Atmosphere scattering (Nishita). Rebuilds the sky mesh, which the atmosphere needs even
        // with no skybox or env atlas, whatever order it is enabled in.
        void setAtmosphereEnabled(bool value);
        bool atmosphereEnabled() const { return _atmosphereEnabled; }

        /// `data` is a 96-byte AtmosphereUniforms-compatible struct.
        void setAtmosphereUniforms(const void* data, size_t size);
        void setAtmosphereUniforms(const AtmosphereUniforms& uniforms) { _atmosphereUniforms = uniforms; }
        [[nodiscard]] const AtmosphereUniforms& atmosphereUniforms() const { return _atmosphereUniforms; }

        /// Which model draws the atmosphere; both read the atmosphere block.
        void setAtmosphereModel(const AtmosphereModel value) { _atmosphereModel = value; }
        [[nodiscard]] AtmosphereModel atmosphereModel() const { return _atmosphereModel; }
        /// What the Hillaire model adds to the block.
        [[nodiscard]] const HillaireAtmosphereSettings& hillaireAtmosphere() const { return _hillaireAtmosphere; }
        HillaireAtmosphereSettings& hillaireAtmosphere() { return _hillaireAtmosphere; }
        void setHillaireAtmosphere(const HillaireAtmosphereSettings& value) { _hillaireAtmosphere = value; }

        const void* atmosphereUniformData() const { return &_atmosphereUniforms; }
        size_t atmosphereUniformSize() const { return sizeof(_atmosphereUniforms); }

    private:
        void resetSkyMesh();

        std::shared_ptr<GraphicsDevice> _device;

        // Off: each shadowed local light owns its own map and at most two light through the main
        // array (the path PCSS local shadows need).
        bool _clusteredLightingEnabled = true;

        LightingParams _lighting;

        // sRGB.
        Color _ambientLight = Color(0, 0, 0);

        std::array<Vector3, 9> _ambientSH{};
        bool _hasAmbientSH = false;

        FogParams _fog;

        int _skyboxMip = 0;

        // Scene settings changed that may need shaders recompiled.
        bool _updateShaders = true;

        std::shared_ptr<LayerComposition> _layers;
        ComponentRegistry* _componentRegistry = nullptr;

        std::unique_ptr<Sky> _sky;

        std::unique_ptr<Immediate> _immediate;

        float _skyboxIntensity = 1.0f;
        Quaternion _skyboxRotation = Quaternion(0.0f, 0.0f, 0.0f, 1.0f);
        UserShaderData _userShaderData;
        float _exposure = 1.0f;
        bool _physicalUnits = false;
        int _skyType = SKYTYPE_INFINITE;

        Texture* _envAtlas = nullptr;
        Texture* _skyboxCubeMap = nullptr;
        std::shared_ptr<Material> _skyMaterial;

        Texture* _reflectionProbeCube = nullptr;
        Vector3 _reflectionProbePos{0.0f, 0.0f, 0.0f};
        Vector3 _reflectionProbeBoxMin{-1.0f, -1.0f, -1.0f};
        Vector3 _reflectionProbeBoxMax{1.0f, 1.0f, 1.0f};
        bool _reflectionProbeBoxProjection = true;
        float _reflectionProbeIntensity = 1.0f;

        int _toneMapping = TONEMAP_LINEAR;
        bool _debugNormalMapsEnabled = false;
        bool _atmosphereEnabled = false;

        AtmosphereUniforms _atmosphereUniforms;
        AtmosphereModel _atmosphereModel = AtmosphereModel::Nishita;
        HillaireAtmosphereSettings _hillaireAtmosphere;

        std::vector<Texture*> _prefilteredCubemaps;
        std::unique_ptr<Texture> _internalEnvAtlas;   // built from _prefilteredCubemaps
    };
}

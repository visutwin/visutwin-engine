// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2026
//
// A water surface on the script's entity, whose render component holds a roughly horizontal,
// tessellated plane: planar or sky reflection, planar refraction, depth effects from the scene
// depth grab (absorption, soft shore, foam), Gerstner waves, one directional light, and from
// below the Snell window and underwater fog.
//
// applyUnderwaterEffects gives other materials the fog below the water and caustics; they read
// the scene's user shader data (Scene::setUserShaderData), which the script owns while it lives.
//
// Put the water on a layer of its own drawn after the skybox: the reflection and refraction
// cameras render every layer of the main camera except the water's, the UI and the depth layer.
//
// DEVIATIONS:
// - another material's underwater effects are a chunk override of it, not global chunks and a define.
// - the internal cameras use linear tone mapping while the main camera renders through a camera frame.
//
#pragma once

#include <memory>
#include <utility>
#include <vector>

#include "core/math/color.h"
#include "core/math/vector3.h"
#include "framework/destroyWatch.h"
#include "framework/script/script.h"
#include "framework/script/scriptRegistry.h"

namespace visutwin::canvas
{
    class Entity;
    class Material;
    class MeshInstance;
    class PlanarRenderer;
    class Scene;
    class Texture;

    enum class WaterReflection
    {
        Planar,   // the scene mirrored by the water plane
        Sky,      // the scene's environment atlas only
        None
    };

    class Water : public Script
    {
    public:
        SCRIPT_NAME("Water")

        Water();
        ~Water() override;

        void initialize() override;
        void postUpdate(float dt) override;

        /// Required.
        void setCameraEntity(Entity* entity);
        /// None leaves the water unlit by the sun.
        void setLightEntity(Entity* entity);

        /// Fog only below the water level and caustics; both false removes the override. Active
        /// while any Water script provides their values.
        static void applyUnderwaterEffects(Material& material, bool heightFog, bool caustics);

        // ---- Settings, read every frame.

        /// Two scrolling layers; a flat one when null. Borrowed.
        Texture* normalMap = nullptr;
        /// The normal map when null. Borrowed.
        Texture* causticsMap = nullptr;

        WaterReflection reflectionSource = WaterReflection::Planar;
        bool refraction = true;
        bool obliqueClipping = true;
        float clipBias = 0.1f;
        float textureScale = 0.5f;
        bool depthEffects = true;

        Color shallowColor = Color(0.6f, 0.9f, 0.85f, 1.0f);
        Color deepColor = Color(0.03f, 0.16f, 0.24f, 1.0f);
        float depthFade = 3.0f;
        float shoreSoftness = 0.3f;
        float opacity = 0.8f;

        float rippleTiling = 0.1f;
        float rippleSpeed = 0.05f;
        float bumpiness = 0.5f;
        float distortion = 0.03f;
        float fresnelPower = 5.0f;
        float reflectionStrength = 1.0f;
        float skyBlur = 0.0f;
        float specularPower = 256.0f;
        float specularIntensity = 1.0f;
        float diffuseIntensity = 0.35f;

        bool foam = true;
        Color foamColor = Color(1.0f, 1.0f, 1.0f, 1.0f);
        float foamDepth = 0.5f;

        float causticsTiling = 0.09f;
        float causticsSpeed = 0.04f;
        float causticsStrength = 1.5f;
        float causticsDepth = 3.0f;
        float snellWindow = 0.35f;

        bool waves = false;
        float waveAmplitude = 0.15f;
        float waveLength = 8.0f;
        float waveSpeed = 1.0f;
        float waveSteepness = 0.4f;
        float waveFiltering = 1.0f;
        float waveDirection = 0.0f;
        float swellAmplitude = 0.25f;
        float swellLength = 35.0f;
        float swellSpeed = 1.0f;
        float swellDirection = 40.0f;

    private:
        class WaterMaterial;

        struct PlanarCamera
        {
            Entity* entity = nullptr;
            PlanarRenderer* renderer = nullptr;
        };

        bool setUp();
        PlanarCamera createPlanarCamera(const char* name, bool reflection);
        void updatePlanarCamera(PlanarCamera& camera, const Vector3& planePoint, const Vector3& planeNormal);
        void enableCameras(bool value);
        void requestDepthMap(bool value);
        void releaseAll();

        Entity* _cameraEntity = nullptr;
        DestroyWatch _cameraWatch;
        Entity* _lightEntity = nullptr;
        DestroyWatch _lightWatch;

        std::shared_ptr<WaterMaterial> _material;
        std::vector<std::pair<MeshInstance*, Material*>> _originalMaterials;
        std::shared_ptr<Texture> _fallbackNormalMap;
        std::weak_ptr<Scene> _scene;
        PlanarCamera _reflection;
        DestroyWatch _reflectionWatch;
        PlanarCamera _refraction;
        DestroyWatch _refractionWatch;
        bool _depthMapRequested = false;
        bool _setUpReported = false;
        float _time = 0.0f;
    };
}

REGISTER_SCRIPT(visutwin::canvas::Water, "Water")

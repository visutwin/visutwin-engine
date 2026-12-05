// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// CPU cluster grid of local lights and decals, uploaded by the renderer.
//
#pragma once

#include <cstdint>
#include <vector>

#include "core/math/color.h"
#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "core/math/vector4.h"
#include "core/shape/boundingBox.h"
#include "scene/constants.h"

namespace visutwin::canvas
{
    /// Configuration for the 3D cluster grid.
    struct ClusterConfig
    {
        int cellsX = 12;
        int cellsY = 16;
        int cellsZ = 12;
        // Max entries per cell; the shader loops dynamically, so raising it costs only memory.
        int maxLightsPerCell = 48;

        int totalCells() const { return cellsX * cellsY * cellsZ; }
    };

    /// GPU light record; matches ClusterLight in forward/forward-fragment-head.slang.
    struct alignas(16) GpuClusteredLight
    {
        float positionRange[4] = {};     // xyz=position, w=range
        float directionSpot[4] = {};     // xyz=direction, w=outerConeCos
        float colorIntensity[4] = {};    // xyz=color(linear), w=intensity, from lightRadiance
        // x innerConeCos, y isSpot, z falloffLinear, w cookie: 0 none, else
        // (CookieChannel + 1) * 2 + intensity (decodeClusterCookie). A cookie reads shadowMatrix.
        float params[4] = {};
        // A spot: the world-to-atlas-rect shadow VP. An omni: atlas rect (x, y, size, edge
        // pixels) in the first column and (near, far, relative bias, unused) in the second.
        float shadowMatrix[16] = {};
        float shadowData[4] = {};        // x=castShadows(0/1), y=normalOffsetBias,
                                         // z=intensity, w=1 spot / 2 omni
        // An area light's world half axes, with the LightShape in areaHalfWidth.w (0 punctual).
        // areaHalfHeight.w: the MASK_AFFECT_DYNAMIC (1) / LIGHTMAPPED (2) bits, matched against
        // the draw's accepted bit (clusterParams2.y).
        float areaHalfWidth[4] = {};
        float areaHalfHeight[4] = {};
    };
    static_assert(sizeof(GpuClusteredLight) == 176);

    /// Light properties handed to WorldClusters.
    struct ClusterLightData
    {
        Vector3 position;
        Vector3 direction = Vector3(0.0f, -1.0f, 0.0f);
        Color color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        float intensity = 0.0f;
        float range = 10.0f;
        float innerConeAngle = 0.0f;
        float outerConeAngle = 45.0f;
        bool isSpot = false;
        bool falloffModeLinear = true;
        // Only the DYNAMIC and LIGHTMAPPED bits reach the GPU; a bake-only light is not clustered.
        uint32_t lightMask = MASK_AFFECT_DYNAMIC;

        bool castShadows = false;
        Matrix4 shadowMatrix = Matrix4::identity();  // spot: world→atlas-rect shadow VP
        Vector4 atlasViewport = Vector4(0.0f, 0.0f, 1.0f, 1.0f);  // the light's slot
        // Omni faces store perspective depth over [near, far]; the bias is a fraction of the range.
        float shadowNear = 0.01f;
        float shadowFar = 10.0f;
        float shadowRangeBias = 0.0f;
        // No depth bias in the shader for a spot (the pass uses polygon offset), only this
        // receiver normal offset.
        float shadowNormalBias = 0.0f;
        float shadowIntensity = 1.0f;

        // The cookie is copied into the light's rect of the cookie atlas; a shadowless spot
        // still fills shadowMatrix.
        bool hasCookie = false;
        float cookieIntensity = 1.0f;
        uint32_t cookieChannel = 0;   // CookieChannel: 0 rgb, 1 r, 2 g, 3 b, 4 a

        // An area light's shape (LightShape) and world half axes; 0 = punctual.
        uint32_t shape = 0;
        Vector3 areaHalfWidth = Vector3(0.0f);
        Vector3 areaHalfHeight = Vector3(0.0f);
    };

    /**
     * A projected decal: a grid entry the light loop skips (mask bits 0, NEGATIVE range) and the
     * decal loop applies. Packing in WorldClusters::packDecal.
     */
    struct ClusterDecalData
    {
        Matrix4 world = Matrix4::identity();   // the unit box [-0.5, 0.5]^3 to world
        Color linearColor = Color(1.0f, 1.0f, 1.0f, 1.0f);
        float opacity = 1.0f;
        uint32_t textureLane = 0;   // packBindlessLane; 0 reads the white placeholder
        uint32_t normalLane = 0;    // 0: no normal map
        float normalStrength = 1.0f;
        float angleFade = 0.25f;
        float edgeFade = 0.1f;
    };

    /// Whether a light is lit at runtime (affects dynamic or lightmapped meshes) and so belongs
    /// in a cluster grid.
    inline bool clusterAdmitsLight(const uint32_t lightMask)
    {
        return (lightMask & (MASK_AFFECT_DYNAMIC | MASK_AFFECT_LIGHTMAPPED)) != 0u;
    }

    /// CPU 3D grid of local lights and decals: each cell lists the entries whose bounds overlap
    /// it, and the fragment shader evaluates only its cell's entries.
    class WorldClusters
    {
    public:
        explicit WorldClusters(const ClusterConfig& config = ClusterConfig{});

        /// Builds the grid and packs the GPU arrays. The grid is sized from the lights alone,
        /// not the camera.
        void update(const std::vector<ClusterLightData>& localLights,
            const std::vector<ClusterDecalData>& decals = {});

        /// How many of the entries are decals (they follow the lights).
        int decalCount() const { return _decalCount; }

        const GpuClusteredLight* lightData() const { return _gpuLights.data(); }
        size_t lightDataSize() const { return _gpuLights.size() * sizeof(GpuClusteredLight); }
        int lightCount() const { return static_cast<int>(_gpuLights.size()); }

        const uint8_t* cellData() const { return _cellData.data(); }
        size_t cellDataSize() const { return _cellData.size(); }

        const Vector3& boundsMin() const { return _boundsMin; }
        Vector3 boundsRange() const { return _boundsMax - _boundsMin; }
        Vector3 cellsCountByBoundsSize() const;

        const ClusterConfig& config() const { return _config; }

    private:
        void collectLights(const std::vector<ClusterLightData>& localLights,
            const std::vector<ClusterDecalData>& decals);
        void computeGridBounds();
        void assignLightsToCells();
        void packGpuLights();
        static void packDecal(const ClusterDecalData& decal, GpuClusteredLight& gpu);

        ClusterConfig _config;

        struct LightEntry
        {
            ClusterLightData data;
            float outerConeCos = 1.0f;
            float innerConeCos = 1.0f;
            BoundingBox aabb;
            bool decal = false;
            ClusterDecalData decalData;
        };
        int _decalCount = 0;

        std::vector<LightEntry> _lights;
        std::vector<GpuClusteredLight> _gpuLights;

        // Flat cell data: totalCells * maxLightsPerCell uint8 indices (1-based; 0=empty).
        std::vector<uint8_t> _cellData;
        std::vector<int> _cellCounts;

        Vector3 _boundsMin = Vector3(0.0f);
        Vector3 _boundsMax = Vector3(0.0f);

        bool _warnedOverflow = false;
    };
}

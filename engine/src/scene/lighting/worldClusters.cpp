// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//

#include "worldClusters.h"
#include "lightTextureAtlas.h"

#include <limits>

#include "lightBounds.h"
#include "platform/graphics/lightRadiance.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    WorldClusters::WorldClusters(const ClusterConfig& config)
        : _config(config)
    {
        const size_t cellCount = static_cast<size_t>(_config.totalCells());
        const size_t cellDataSize = cellCount * static_cast<size_t>(_config.maxLightsPerCell);
        _cellData.resize(cellDataSize, 0u);
    }

    Vector3 WorldClusters::cellsCountByBoundsSize() const
    {
        const auto range = boundsRange();
        const float rx = range.getX() > 1e-6f ? static_cast<float>(_config.cellsX) / range.getX() : 0.0f;
        const float ry = range.getY() > 1e-6f ? static_cast<float>(_config.cellsY) / range.getY() : 0.0f;
        const float rz = range.getZ() > 1e-6f ? static_cast<float>(_config.cellsZ) / range.getZ() : 0.0f;
        return {rx, ry, rz};
    }

    void WorldClusters::update(const std::vector<ClusterLightData>& localLights,
        const std::vector<ClusterDecalData>& decals)
    {
        _warnedOverflow = false;

        collectLights(localLights, decals);
        computeGridBounds();
        assignLightsToCells();
        packGpuLights();
    }

    void WorldClusters::collectLights(const std::vector<ClusterLightData>& localLights,
        const std::vector<ClusterDecalData>& decals)
    {
        _lights.clear();
        _decalCount = 0;
        _lights.reserve(std::min(localLights.size(), static_cast<size_t>(255)));

        const auto toRadians = [](const float degrees) {
            return degrees * (std::numbers::pi_v<float> / 180.0f);
        };

        for (size_t i = 0; i < localLights.size() && _lights.size() < 255; ++i) {
            const auto& ld = localLights[i];

            if (ld.intensity <= 0.0f || ld.range <= 0.0f || !clusterAdmitsLight(ld.lightMask)) {
                continue;
            }

            LightEntry entry;
            entry.data = ld;
            entry.outerConeCos = std::cos(toRadians(std::max(ld.outerConeAngle, 0.0f)));
            entry.innerConeCos = std::cos(toRadians(std::max(ld.innerConeAngle, 0.0f)));
            if (entry.innerConeCos < entry.outerConeCos) {
                entry.innerConeCos = entry.outerConeCos;
            }

            // A spot is bounded by its cone, not its range sphere: the grid is sized from these
            // bounds, so slack coarsens every cell.
            entry.aabb = ld.isSpot
                ? spotConeAabb(ld.position, ld.direction, ld.range, ld.outerConeAngle)
                : omniAabb(ld.position, ld.range);

            _lights.push_back(entry);
        }

            // Decals after the lights, in application order, within the same 255 byte indices.
        for (size_t i = 0; i < decals.size() && _lights.size() < 255; ++i) {
            LightEntry entry;
            entry.decal = true;
            entry.decalData = decals[i];
            // The unit box's world bound.
            const Matrix4& world = decals[i].world;
            const Vector3 reach = (Vector3(world.getColumn(0)).abs() + Vector3(world.getColumn(1)).abs() +
                Vector3(world.getColumn(2)).abs()) * 0.5f;
            entry.aabb = BoundingBox(Vector3(world.getColumn(3)), reach);
            _lights.push_back(entry);
            ++_decalCount;
        }
        if (_lights.size() == 255 && localLights.size() + decals.size() > 255 && !_warnedOverflow) {
            spdlog::warn("WorldClusters: more than 255 clustered lights and decals; the rest are dropped");
        }
    }

    void WorldClusters::computeGridBounds()
    {
        if (_lights.empty()) {
            // Nothing samples an empty grid; a degenerate volume would divide by zero.
            _boundsMin = Vector3(0.0f);
            _boundsMax = Vector3(1.0f);
        } else {
            // The union of the light bounds only: a fragment outside it is outside every
            // light's range, and the shader skips fragments outside the grid.
            Vector3 bMin(std::numeric_limits<float>::max());
            Vector3 bMax(std::numeric_limits<float>::lowest());

            for (const auto& light : _lights) {
                const auto lightMin = light.aabb.center() - light.aabb.halfExtents();
                const auto lightMax = light.aabb.center() + light.aabb.halfExtents();

                bMin = Vector3::min(bMin, lightMin);
                bMax = Vector3::max(bMax, lightMax);
            }

            _boundsMin = bMin;
            _boundsMax = bMax;
        }

        constexpr float eps = 0.001f;
        const auto range = _boundsMax - _boundsMin;
        const Vector3 padding(range.getX() < eps ? eps : 0.0f, range.getY() < eps ? eps : 0.0f,
            range.getZ() < eps ? eps : 0.0f);
        _boundsMax = _boundsMax + padding;
    }

    void WorldClusters::assignLightsToCells()
    {
        const size_t cellCount = static_cast<size_t>(_config.totalCells());
        const int maxPerCell = _config.maxLightsPerCell;
        const size_t cellDataSize = cellCount * static_cast<size_t>(maxPerCell);

        if (_cellData.size() != cellDataSize) {
            _cellData.resize(cellDataSize);
        }
        std::memset(_cellData.data(), 0, _cellData.size());

        if (_lights.empty()) {
            return;
        }

        const auto range = boundsRange();
        const float invRangeX = range.getX() > 1e-6f ? 1.0f / range.getX() : 0.0f;
        const float invRangeY = range.getY() > 1e-6f ? 1.0f / range.getY() : 0.0f;
        const float invRangeZ = range.getZ() > 1e-6f ? 1.0f / range.getZ() : 0.0f;
        const Vector3 invRange(invRangeX, invRangeY, invRangeZ);
        const Vector3 cells(static_cast<float>(_config.cellsX), static_cast<float>(_config.cellsY),
            static_cast<float>(_config.cellsZ));

        _cellCounts.assign(cellCount, 0);
        auto& cellCounts = _cellCounts;

        for (int lightIdx = 0; lightIdx < static_cast<int>(_lights.size()); ++lightIdx) {
            const auto& light = _lights[lightIdx];

            const auto lMin = light.aabb.center() - light.aabb.halfExtents();
            const auto lMax = light.aabb.center() + light.aabb.halfExtents();

            const Vector3 cellMin = ((lMin - _boundsMin) * invRange * cells).floor();
            const Vector3 cellMax = ((lMax - _boundsMin) * invRange * cells).floor();

            int cellMinX = static_cast<int>(cellMin.getX());
            int cellMinY = static_cast<int>(cellMin.getY());
            int cellMinZ = static_cast<int>(cellMin.getZ());
            int cellMaxX = static_cast<int>(cellMax.getX());
            int cellMaxY = static_cast<int>(cellMax.getY());
            int cellMaxZ = static_cast<int>(cellMax.getZ());

            cellMinX = std::clamp(cellMinX, 0, _config.cellsX - 1);
            cellMinY = std::clamp(cellMinY, 0, _config.cellsY - 1);
            cellMinZ = std::clamp(cellMinZ, 0, _config.cellsZ - 1);
            cellMaxX = std::clamp(cellMaxX, 0, _config.cellsX - 1);
            cellMaxY = std::clamp(cellMaxY, 0, _config.cellsY - 1);
            cellMaxZ = std::clamp(cellMaxZ, 0, _config.cellsZ - 1);

            // 1-based light index (0 is empty).
            const uint8_t lightIdx1 = static_cast<uint8_t>(lightIdx + 1);

            for (int y = cellMinY; y <= cellMaxY; ++y) {
                for (int z = cellMinZ; z <= cellMaxZ; ++z) {
                    for (int x = cellMinX; x <= cellMaxX; ++x) {
                        const int cellIndex = y * _config.cellsX * _config.cellsZ
                                            + z * _config.cellsX
                                            + x;
                        const int count = cellCounts[cellIndex];
                        if (count < maxPerCell) {
                            _cellData[static_cast<size_t>(cellIndex * maxPerCell + count)] = lightIdx1;
                            cellCounts[cellIndex] = count + 1;
                        } else if (!_warnedOverflow) {
                            spdlog::warn("WorldClusters: cell ({},{},{}) exceeded maxLightsPerCell={}, some lights dropped",
                                x, y, z, maxPerCell);
                            _warnedOverflow = true;
                        }
                    }
                }
            }
        }
    }

    void WorldClusters::packDecal(const ClusterDecalData& decal, GpuClusteredLight& gpu)
    {
        gpu = GpuClusteredLight{};
        const Matrix4& world = decal.world;
        Vector3(world.getColumn(3)).store(gpu.positionRange);
        gpu.positionRange[3] = -1.0f;
        const Vector3 up = Vector3(world.getColumn(1)).normalized();
        up.store(gpu.directionSpot);
        gpu.directionSpot[3] = decal.edgeFade;
        gpu.colorIntensity[0] = decal.linearColor.r;
        gpu.colorIntensity[1] = decal.linearColor.g;
        gpu.colorIntensity[2] = decal.linearColor.b;
        gpu.colorIntensity[3] = decal.opacity;
        // The lanes travel as float bits, read back with asuint.
        std::memcpy(&gpu.params[0], &decal.textureLane, sizeof(float));
        std::memcpy(&gpu.params[1], &decal.normalLane, sizeof(float));
        gpu.params[2] = decal.normalStrength;
        gpu.params[3] = decal.angleFade;
        world.inverse().store(gpu.shadowMatrix);
        Vector3(world.getColumn(0)).normalized().store(gpu.areaHalfWidth);
        gpu.areaHalfWidth[3] = 0.0f;
        // Mask bits 0: the light loop skips the entry for every draw.
        gpu.areaHalfHeight[3] = 0.0f;
    }

    void WorldClusters::packGpuLights()
    {
        _gpuLights.resize(_lights.size());

        for (size_t i = 0; i < _lights.size(); ++i) {
            const auto& entry = _lights[i];
            const auto& ld = entry.data;
            auto& gpu = _gpuLights[i];
            if (entry.decal) {
                packDecal(entry.decalData, gpu);
                continue;
            }

            ld.position.store(gpu.positionRange);
            gpu.positionRange[3] = ld.range;

            ld.direction.store(gpu.directionSpot);
            gpu.directionSpot[3] = entry.outerConeCos;

            // lightRadiance, as the main light array.
            const LightRadiance radiance = lightRadiance(ld.color, ld.intensity);
            gpu.colorIntensity[0] = radiance.linearColor[0];
            gpu.colorIntensity[1] = radiance.linearColor[1];
            gpu.colorIntensity[2] = radiance.linearColor[2];
            gpu.colorIntensity[3] = radiance.intensity;

            gpu.params[0] = entry.innerConeCos;
            gpu.params[1] = ld.isSpot ? 1.0f : 0.0f;
            gpu.params[2] = ld.falloffModeLinear ? 1.0f : 0.0f;
            gpu.params[3] = ld.hasCookie
                ? (static_cast<float>(ld.cookieChannel) + 1.0f) * 2.0f + std::clamp(ld.cookieIntensity, 0.0f, 1.0f)
                : 0.0f;

            // The renderer sets castShadows only for a light the atlas gave a slot this frame.
            const bool hasShadow = ld.castShadows;
            gpu.shadowData[0] = hasShadow ? 1.0f : 0.0f;
            gpu.shadowData[1] = ld.shadowNormalBias;
            gpu.shadowData[2] = ld.shadowIntensity;
            gpu.shadowData[3] = ld.isSpot ? 1.0f : 2.0f;

            ld.areaHalfWidth.store(gpu.areaHalfWidth);
            gpu.areaHalfWidth[3] = static_cast<float>(ld.shape);
            ld.areaHalfHeight.store(gpu.areaHalfHeight);
            // The draw's accepted bit must be set here.
            gpu.areaHalfHeight[3] = static_cast<float>(ld.lightMask & (MASK_AFFECT_DYNAMIC | MASK_AFFECT_LIGHTMAPPED));
            const bool hasAtlasRect = hasShadow || ld.hasCookie;
            if (hasAtlasRect && !ld.isSpot) {
                // Omni: the rect and depth range instead of a matrix (see GpuClusteredLight).
                for (float& value : gpu.shadowMatrix) {
                    value = 0.0f;
                }
                ld.atlasViewport.store(gpu.shadowMatrix);  // xyz; w is overwritten below
                gpu.shadowMatrix[3] = static_cast<float>(LightTextureAtlas::kShadowEdgePixels);
                gpu.shadowMatrix[4] = ld.shadowNear;
                gpu.shadowMatrix[5] = ld.shadowFar;
                gpu.shadowMatrix[6] = ld.shadowRangeBias;
                gpu.shadowMatrix[7] = 0.0f;
            } else if (hasAtlasRect) {
                // Matrix4's storage is already the GPU's column-major order.
                ld.shadowMatrix.store(gpu.shadowMatrix);
            }
        }
    }
}

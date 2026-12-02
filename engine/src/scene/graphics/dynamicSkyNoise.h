// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 17.10.2026
//
// The CPU-generated noise textures of DynamicSkyEffect's clouds, shared per device: cloudMap
// (256^2 RGBA8 weather), shapeMap (64^3 Perlin-Worley) and detailMap (32^3 cellular), the 3D ones
// as 2D texture-array layers. The generators reproduce upstream's arithmetic bit for bit.
//
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Texture;

    namespace dynamic_sky_noise
    {
        /// The CPU halves, for tests: tileable RGBA8 2D noise, and R8 3D noise layer-major, as stored.
        std::vector<uint8_t> cloudMapData(int size = 256);
        std::vector<uint8_t> shapeMapData(int size = 64);
        std::vector<uint8_t> detailMapData(int size = 32);

        /// Upstream's 2D lattice hash, to 0-1.
        double hash2(int x, int y, int seed);
    }

    class DynamicSkyNoise
    {
    public:
        explicit DynamicSkyNoise(GraphicsDevice* device) : _device(device) {}
        ~DynamicSkyNoise();

        /// The noise of a device, shared while any effect holds it; created on first use.
        static std::shared_ptr<DynamicSkyNoise> forDevice(GraphicsDevice* device);

        Texture* cloudMap();
        Texture* shapeMap();
        Texture* detailMap();
        /// The 32x32 blue noise tile (RGBA8, nearest, repeating) the volumetric march jitters by.
        Texture* blueNoise();

    private:
        GraphicsDevice* _device = nullptr;
        std::shared_ptr<Texture> _cloudMap;
        std::shared_ptr<Texture> _shapeMap;
        std::shared_ptr<Texture> _detailMap;
        std::shared_ptr<Texture> _blueNoise;
    };
}

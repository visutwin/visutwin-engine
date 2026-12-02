// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <core/shape/boundingBox.h>

namespace visutwin::canvas
{
    /**
     * Per-splat GPU record (40 bytes), a storage buffer at vertex slot 7.
     * DEVIATION: the covariance (Sigma = R S^2 R^T, upper triangle) is precomputed on the CPU
     * and stored in one buffer, where upstream packs textures and computes it in the shader.
     */
    struct GpuSplat
    {
        float center[3];
        uint32_t color;    // RGBA8: SH0-decoded color + sigmoid opacity
        float covA[3];     // Sigma00, Sigma01, Sigma02
        float covB[3];     // Sigma11, Sigma12, Sigma22
    };
    static_assert(sizeof(GpuSplat) == 40);

    /**
     * A Gaussian splat set parsed from a 3DGS PLY (uncompressed float or SuperSplat compressed,
     * auto-detected): GPU records, centres for the sorter, and the model-space bounds.
     *
     * SH bands 1-4 are stored coefficient-major interleaved (`[c0.r, c0.g, c0.b, c1.r, ...]`,
     * shFloatsPerSplat per splat). DEVIATION: raw floats in a storage buffer, where upstream
     * quantizes them into a texture.
     */
    class GSplatData
    {
    public:
        static std::unique_ptr<GSplatData> loadPly(const std::string& path);

        /// Splats with ACTIVATED values (linear scale, post-sigmoid opacity), as
        /// KHR_gaussian_splatting stores them. Per splat: position xyz, rotation xyzw, scale xyz,
        /// opacity, SH degree-0 rgb, then for `shBands` 1-3 the higher coefficients
        /// coefficient-major interleaved.
        struct ActivatedSplats
        {
            size_t count = 0;
            std::vector<float> positions;
            std::vector<float> rotations;
            std::vector<float> scales;
            std::vector<float> opacities;
            std::vector<float> sh0;
            int shBands = 0;
            std::vector<float> shRest;
        };
        static std::unique_ptr<GSplatData> fromActivated(const ActivatedSplats& splats, const std::string& source);

        int numSplats() const { return static_cast<int>(_splats.size()); }
        const std::vector<GpuSplat>& splats() const { return _splats; }
        const std::vector<float>& centers() const { return _centers; }  // xyz per splat
        const BoundingBox& aabb() const { return _aabb; }

        int shBands() const { return _shBands; }   // 0 = SH0 only (no view-dependent color)
        const std::vector<float>& shCoeffs() const { return _shCoeffs; }
        /// The SH floats one splat takes for `bands`: 45 for bands 1-3 (zero-padded), 72 for 4.
        static constexpr int shFloatsPerSplat(const int bands) { return bands > 3 ? 72 : 45; }

    private:
        struct BoundsAccumulator
        {
            Vector3 min = Vector3(std::numeric_limits<float>::max());
            Vector3 max = Vector3(std::numeric_limits<float>::lowest());
            bool set = false;
        };
        void appendSplat(const GpuSplat& splat, BoundsAccumulator& bounds);
        void finishBounds(const BoundsAccumulator& bounds, const std::string& source);
        /// Sets the SH band count and reserves room for `count` splats.
        void reserveSplats(size_t count, int shBands);
        /// Appends one splat's shFloatsPerSplat(shBands()) SH floats.
        void appendShRow(const float* row);

        std::vector<GpuSplat> _splats;
        std::vector<float> _centers;
        std::vector<float> _shCoeffs;
        int _shBands = 0;
        BoundingBox _aabb;
    };
}

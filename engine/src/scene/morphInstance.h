// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace visutwin::canvas
{
    class Morph;

    /** A Morph with its own per-target weights; the strongest MAX_ACTIVE_TARGETS are drawn. */
    class MorphInstance
    {
    public:
        static constexpr int MAX_ACTIVE_TARGETS = 8;

        /** The shaders' MorphParams at vertex buffer slot 10 (80 bytes). */
        struct GpuMorphParams
        {
            uint32_t activeCount = 0;
            uint32_t vertexCount = 0;
            uint32_t pad[2] = {0, 0};
            uint32_t indices[MAX_ACTIVE_TARGETS] = {};
            float weights[MAX_ACTIVE_TARGETS] = {};
        };
        static_assert(sizeof(GpuMorphParams) == 80);

        explicit MorphInstance(std::shared_ptr<Morph> morph);

        const std::shared_ptr<Morph>& morph() const { return _morph; }

        void setWeight(int targetIndex, float weight);
        float weight(int targetIndex) const;
        int weightCount() const { return static_cast<int>(_weights.size()); }
        const std::vector<float>& weights() const { return _weights; }

        /** Recomputed lazily. */
        const GpuMorphParams& gpuParams();

    private:
        std::shared_ptr<Morph> _morph;
        std::vector<float> _weights;
        GpuMorphParams _gpuParams;
        bool _dirty = true;
    };
}

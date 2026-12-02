// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// SkinBatchInstance — matrix palette manager for dynamic batching.
//
// Holds references to the GraphNode of each original mesh instance in a
// dynamic batch.  Each frame, updateMatrices() packs their world transforms
// into a flat float4x4 array (the "palette").  The renderer binds this
// palette at Metal buffer slot 6; the vertex shader indexes into it via
// per-vertex boneIndex to transform vertices on the GPU.
//
// DEVIATION: a standalone class rather than upstream's SkinInstance subclass:
// it shares only the palette upload path with SkinInstance (a float4x4 buffer,
// Metal slot 6, instead of upstream's RGBA32F bone texture), not bones or a skin.
//
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "scene/graphNode.h"

namespace visutwin::canvas
{
    class SkinBatchInstance
    {
    public:
        /// Each node's world transform is one "bone" of the palette.
        explicit SkinBatchInstance(std::vector<GraphNode*> nodes);

        /// Once per frame per dynamic batch.
        void updateMatrices();

        /// N float4x4.
        [[nodiscard]] const float* paletteData() const { return _palette.data(); }

        [[nodiscard]] size_t paletteSizeBytes() const { return _palette.size() * sizeof(float); }

        /// New each time updateMatrices() rewrites the palette, so a frame uploads it once.
        [[nodiscard]] uint64_t paletteVersion() const { return _paletteVersion; }

        /// One per original mesh instance.
        [[nodiscard]] int boneCount() const { return static_cast<int>(_nodes.size()); }

    private:
        std::vector<GraphNode*> _nodes;
        std::vector<float> _palette;  // N x 16 floats (float4x4 per bone)
        uint64_t _paletteVersion;
    };

} // namespace visutwin::canvas

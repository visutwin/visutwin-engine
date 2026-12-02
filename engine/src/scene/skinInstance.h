// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.12.2025
//
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <core/math/matrix4.h>

namespace visutwin::canvas
{
    class GraphNode;
    class Skin;

    /**
     * Generates the matrix palette that skins vertices: per bone
     * inverse(rootNode world) * bone world * inverseBindPose, kept relative to the node for
     * precision (the vertex shader applies the node's model matrix on top).
     *
     * DEVIATION: a float4x4 buffer at slot 6 instead of upstream's bone texture, uploaded once a
     * frame per paletteVersion().
     */
    class SkinInstance
    {
    public:
        explicit SkinInstance(std::shared_ptr<Skin> skin);

        const std::shared_ptr<Skin>& skin() const { return _skin; }

        /** One per skin.inverseBindPose entry. */
        void setBones(std::vector<GraphNode*> bones);
        const std::vector<GraphNode*>& bones() const { return _bones; }
        /** Moves on every setBones(), so bounds cached from the old bones are not reused. */
        uint32_t bonesVersion() const { return _bonesVersion; }

        void setRootBone(GraphNode* rootBone) { _rootBone = rootBone; }
        GraphNode* rootBone() const { return _rootBone; }

        /** Recomputes the palette once a frame; repeat calls in the frame (other passes) no-op. */
        void updateMatrixPalette(GraphNode* rootNode);

        const void* paletteData() const { return _palette.data(); }
        size_t paletteSizeBytes() const { return _palette.size() * sizeof(Matrix4); }

        /** Names the palette's contents; new on every rewrite, so a frame uploads it once. */
        uint64_t paletteVersion() const { return _paletteVersion; }
        int boneCount() const { return static_cast<int>(_palette.size()); }

        /** Called once per frame by the renderer. */
        static void beginFrame() { ++s_frameIndex; }

    private:
        std::shared_ptr<Skin> _skin;
        std::vector<GraphNode*> _bones;
        uint32_t _bonesVersion = 0;
        GraphNode* _rootBone = nullptr;

        // One float4x4 per bone, column-major.
        std::vector<Matrix4> _palette;

        uint64_t _skinUpdateIndex = ~0ull;

        uint64_t _paletteVersion;

        static uint64_t s_frameIndex;
    };
}

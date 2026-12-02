// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <string>
#include <vector>

#include <core/math/matrix4.h>
#include <core/shape/boundingBox.h>

namespace visutwin::canvas
{
    /**
     * Bone names and inverse bind matrices of a skinned mesh, shared by all its SkinInstances.
     */
    class Skin
    {
    public:
        Skin(std::vector<Matrix4> inverseBindPose, std::vector<std::string> boneNames)
            : _inverseBindPose(std::move(inverseBindPose)),
              _boneNames(std::move(boneNames))
        {
        }

        const std::vector<Matrix4>& inverseBindPose() const { return _inverseBindPose; }
        const std::vector<std::string>& boneNames() const { return _boneNames; }
        int boneCount() const { return static_cast<int>(_inverseBindPose.size()); }

        /**
         * Per-bone bind-space AABBs of the vertices each bone influences (from the parser);
         * transformed by each bone's skin matrix and unioned they bound the mesh in any pose.
         */
        void setBoneAabbs(std::vector<BoundingBox> aabbs, std::vector<uint8_t> used)
        {
            _boneAabbs = std::move(aabbs);
            _boneAabbUsed = std::move(used);
        }
        const std::vector<BoundingBox>& boneAabbs() const { return _boneAabbs; }
        const std::vector<uint8_t>& boneAabbUsed() const { return _boneAabbUsed; }
        bool hasBoneAabbs() const { return !_boneAabbs.empty(); }

    private:
        std::vector<Matrix4> _inverseBindPose;
        std::vector<std::string> _boneNames;
        std::vector<BoundingBox> _boneAabbs;
        std::vector<uint8_t> _boneAabbUsed;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.10.2026
//
// A camera's handles to its scene depth and colour maps and its Hi-Z pyramid. The device's grab
// maps are shared (last publisher wins); a handle belongs to ONE camera for its whole life and
// names the map it rendered most recently. Compute kernels read through them.
//
// The texture is held WEAKLY: its producer may free it, and a handle may outlive the texture and
// the camera. A texture that is gone reads as no map.
//
#pragma once

#include <array>
#include <cstdint>
#include <memory>

#include "core/math/matrix4.h"

namespace visutwin::canvas
{
    class Texture;

    /// The scene depth map a camera rendered most recently (Camera::sceneDepthMapHandle).
    struct SceneDepthMapHandle
    {
        /// Expired when the camera has rendered none, or its producer freed it.
        std::weak_ptr<Texture> texture;

        /// Tells this frame's map from one left over from an earlier frame.
        int renderVersion = -1;

        /// The linear camera depth, or (false) depth buffer values decoded with cameraParams.
        /// Every producer here stores depth buffer values.
        bool linear = false;

        /// Only with `linear`: bit-packed into RGBA8 (unsupported by the compute module), or a
        /// coverage-weighted average of reciprocal depths.
        bool packed = false;
        bool reciprocal = false;

        /// 1 / far, far, near, orthographic (1) or perspective (0), captured at publication.
        std::array<float, 4> cameraParams = {0.0f, 0.0f, 0.0f, 0.0f};

        /// The view-projection the shaders were given (jitter included, GL clip), and its inverse.
        Matrix4 viewProjection = Matrix4::identity();
        Matrix4 viewProjectionInverse = Matrix4::identity();

        /// The rendered viewport in texels, row 0 at the top: x, y of the first texel, width,
        /// height.
        std::array<uint32_t, 4> viewport = {0u, 0u, 0u, 0u};

        bool destroyed = false;

        /// Texel size, 0 while there is none; size a dispatch by it, not the canvas.
        uint32_t width() const;
        uint32_t height() const;
    };

    /**
     * The Hi-Z pyramid a camera built most recently (CameraComponent::requestHiZ): an RG32F chain
     * of the nearest (r) and farthest (g) depth buffer value. Level 0 is half the depth map
     * (floored, at least 1); depth texel (x, y) is covered by level k's texel
     * min((x, y) >> (k + 1), size(k) - 1), an odd source's last row and column folded in.
     */
    struct HiZMapHandle
    {
        /// Expired when the camera has built none, or its pass freed it.
        std::weak_ptr<Texture> texture;

        /// The version of the depth it was built from.
        int renderVersion = -1;

        /// The source depth map's size in texels.
        uint32_t depthWidth = 0;
        uint32_t depthHeight = 0;
        uint32_t levels = 0;

        /// As SceneDepthMapHandle, for the depth the pyramid was built from.
        std::array<float, 4> cameraParams = {0.0f, 0.0f, 0.0f, 0.0f};
        Matrix4 viewProjection = Matrix4::identity();
        Matrix4 viewProjectionInverse = Matrix4::identity();
        std::array<uint32_t, 4> viewport = {0u, 0u, 0u, 0u};

        bool destroyed = false;
    };

    /// The scene colour map a camera rendered most recently (Camera::sceneColorMapHandle).
    struct SceneColorMapHandle
    {
        std::weak_ptr<Texture> texture;

        /// Gamma-encoded (straight to a target), or linear (a camera frame's HDR scene).
        bool gamma = false;

        bool destroyed = false;

        /// Texel size, 0 while there is none.
        uint32_t width() const;
        uint32_t height() const;
    };
}

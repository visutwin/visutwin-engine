// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.09.2026
//
// Environment bakes over QuadRender. Each entry point opens its own offline-work scope
// (GraphicsDevice::beginOfflineWork).
//
#pragma once

#include <memory>
#include <vector>

#include "platform/graphics/constants.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class RenderTarget;
    class Texture;

    /// One destination rectangle of a reprojection. `seamPixels` is the border
    /// baked around the rect so a bilinear tap at its edge stays inside it.
    struct EnvBakeRect
    {
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
        int seamPixels = 0;
    };

    struct EnvReprojectRequest
    {
        Texture* target = nullptr;
        Texture* source = nullptr;   // 2D or cubemap; the projection says which
        std::vector<EnvBakeRect> rects;
        TextureProjection sourceProjection = TextureProjection::TEXTUREPROJECTION_EQUIRECT;
        TextureProjection targetProjection = TextureProjection::TEXTUREPROJECTION_EQUIRECT;
        bool encodeRgbp = true;
        bool decodeSrgb = false;
    };

    /**
     * Fill `target`'s six cube faces (an existing cubemap) from `source`, then its mips; with
     * `encodeRgbp` written RGBP. Returns false, target untouched, if the arguments or shader are
     * unusable.
     */
    bool bakeEquirectToCubemap(GraphicsDevice* device, Texture* source,
        Texture* target, bool decodeSrgb, bool encodeRgbp = false);

    /**
     * Fill every mip of `target`, a gamma-encoded RGBA8 cube, from level 0 of `source`, averaging in
     * LINEAR light as an sRGB format's mips would (a blit darkens bright features). A float source
     * is averaged as it is. Pass the same `cache` each call. Returns false when unusable.
     */
    struct CubeMipsCache
    {
        std::vector<std::shared_ptr<RenderTarget>> targets;
        /// The linear average at a coarse level, which the levels below it are averaged from.
        std::shared_ptr<Texture> coarse;
        std::vector<std::shared_ptr<RenderTarget>> coarseTargets;
    };
    bool bakeCubeMipsLinear(GraphicsDevice* device, Texture* source, Texture* target, CubeMipsCache& cache);

    /**
     * Resample `source` into `request.rects` on `target` across equirect, octahedral and cube
     * layouts, in ONE render pass: Apple tile GPUs lose content outside the scissor across passes.
     */
    bool bakeReproject(GraphicsDevice* device, const EnvReprojectRequest& request);

    /// One convolution rectangle. `samples` is `numSamples` float4s (tangent-space direction, mip);
    /// a sample with z <= 0 is skipped.
    struct EnvConvolveBakeRect
    {
        EnvBakeRect rect;
        const float* samples = nullptr;
        int numSamples = 0;
        bool weightByNoL = false;
    };

    struct EnvConvolveRequest
    {
        Texture* target = nullptr;
        Texture* source = nullptr;
        std::vector<EnvConvolveBakeRect> rects;
        bool encodeRgbp = true;
        bool decodeSrgb = false;
    };

    /// Importance-sampled convolution of `source` into `target`'s rects.
    bool bakeConvolve(GraphicsDevice* device, const EnvConvolveRequest& request);

    /// The atlas bake: reproject rects, then convolve rects, in ONE render pass (required: Apple tile
    /// GPUs lose content outside the scissor across passes).
    struct EnvAtlasRequest
    {
        Texture* target = nullptr;
        Texture* reprojectSource = nullptr;
        TextureProjection reprojectSourceProjection = TextureProjection::TEXTUREPROJECTION_EQUIRECT;
        TextureProjection reprojectTargetProjection = TextureProjection::TEXTUREPROJECTION_EQUIRECT;
        std::vector<EnvBakeRect> reprojectRects;
        // Per-rect sources parallel to reprojectRects; empty or null means reprojectSource. All cubes
        // or all 2D.
        std::vector<Texture*> reprojectRectSources;
        Texture* convolveSource = nullptr;
        std::vector<EnvConvolveBakeRect> convolveRects;
        /// The layout the convolved rects are written in: equirect or octahedral.
        TextureProjection convolveTargetProjection = TextureProjection::TEXTUREPROJECTION_EQUIRECT;
        bool encodeRgbp = true;
        bool decodeSrgb = false;
    };

    bool bakeEnvAtlas(GraphicsDevice* device, const EnvAtlasRequest& request);
}

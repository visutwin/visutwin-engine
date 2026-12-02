// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.04.2026
//
#pragma once

#include <memory>
#include <vector>

#include "platform/graphics/constants.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Texture;

    struct EnvReprojectRect
    {
        int rectX = 0;
        int rectY = 0;
        int rectW = 0;
        int rectH = 0;
        int seamPixels = 1;
    };

    struct EnvReprojectOptions
    {
        std::shared_ptr<Texture> source;
        bool sourceIsCubemap = false;
        std::shared_ptr<Texture> target;
        std::vector<EnvReprojectRect> rects;
        bool encodeRgbp = true;
        bool decodeSrgb = false;

        // Unset: read off the textures (cube for a cubemap, else Texture::projection(), NONE meaning
        // EQUIRECT).
        TextureProjection sourceProjection = TextureProjection::TEXTUREPROJECTION_NONE;
        TextureProjection targetProjection = TextureProjection::TEXTUREPROJECTION_NONE;
    };

    void reprojectTexture(GraphicsDevice* device, const EnvReprojectOptions& options);

    // samples: numSamples × 4 floats (tangentX, tangentY, tangentZ, mipLevel).
    // Must remain valid for the duration of the convolveTexture() call.
    struct EnvConvolveRect
    {
        int rectX = 0;
        int rectY = 0;
        int rectW = 0;
        int rectH = 0;
        int seamPixels = 1;
        const float* samples = nullptr;
        int numSamples = 0;
        // NoL-weighted average, for the GGX specular prefilter; Lambert and Phong average uniformly.
        bool weightByNoL = false;
    };

    struct EnvConvolveOptions
    {
        std::shared_ptr<Texture> source;
        bool sourceIsCubemap = false;
        std::shared_ptr<Texture> target;
        std::vector<EnvConvolveRect> rects;
        bool encodeRgbp = true;
        bool decodeSrgb = false;
    };

    void convolveTexture(GraphicsDevice* device, const EnvConvolveOptions& options);

    struct EnvAtlasBakeOptions
    {
        std::shared_ptr<Texture> target;

        std::shared_ptr<Texture> reprojectSource;
        bool reprojectSourceIsCubemap = false;
        std::vector<EnvReprojectRect> reprojectRects;

        std::shared_ptr<Texture> convolveSource;
        bool convolveSourceIsCubemap = false;
        std::vector<EnvConvolveRect> convolveRects;

        bool encodeRgbp = true;
        bool decodeSrgb = false;
    };

    void bakeEnvAtlas(GraphicsDevice* device, const EnvAtlasBakeOptions& options);

    // A mipmapped RGBA32F cube from an equirect.
    std::shared_ptr<Texture> equirectToCubemap(GraphicsDevice* device,
        const std::shared_ptr<Texture>& source, int faceSize, bool decodeSrgb = false);
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Texture;

    // Atlas layout (for size=512):
    //   Mipmaps (direct resample):
    //     level 0: rect(0, 0, 512, 256)
    //     level 1..6: diagonal shrink
    //   Reflections (GGX prefiltered), left column of lower half:
    //     blur 1: rect(0, 256, 256, 128)  specularPower=512
    //     blur 2..6: shrinking vertically
    //   Ambient (Lambert irradiance):
    //     rect(128, 384, 64, 32)
    class EnvLighting
    {
    public:
        static Texture* generateAtlas(GraphicsDevice* device, Texture* source,
                                      int size = 512,
                                      int numReflectionSamples = 1024,
                                      int numAmbientSamples = 2048);

        /**
         * Into `target` when it is a `size` x `size` atlas (an earlier result), else into a new texture
         * the caller owns; returns it either way. `source` is an equirect or a MIPMAPPED linear cube
         * (used as is, so re-baking allocates nothing). `decodeSrgb` reads a gamma-encoded source.
         */
        static Texture* generateAtlas(GraphicsDevice* device, Texture* source, Texture* target,
                                      int size, int numReflectionSamples, int numAmbientSamples,
                                      bool decodeSrgb = false);

        /// A skybox cube (RGBP RGBA8) from an RGBA32F HDR or RGBA8 sRGB equirect. The caller owns it;
        /// null on failure.
        static Texture* generateSkyboxCubemap(GraphicsDevice* device, Texture* source, int size = 0);

        /**
         * An env atlas of `size` (a multiple of 512 keeps the layout exact) from six PREFILTERED linear
         * cubes: sources[0] the mips and ambient, sources[1..5] the blurry levels (`legacyAmbient`
         * reprojects the ambient from sources[5]). RGBM / RGBP sources are not decoded. The caller owns
         * the result; null on failure.
         */
        static Texture* generatePrefilteredAtlas(GraphicsDevice* device, const std::vector<Texture*>& sources,
            int size = 512, int numAmbientSamples = 2048, bool legacyAmbient = false);

    private:
        static void hemisphereSampleGGX(float& hx, float& hy, float& hz, float xi1, float xi2, float a);
        static void hemisphereSampleLambert(float& hx, float& hy, float& hz, float xi1, float xi2);
        static float D_GGX(float NoH, float linearRoughness);

        static int getRequiredSamplesGGX(int numSamples, int specularPower);

        static std::vector<float> generateLambertSampleTable(int numSamples, int sourceTotalPixels);
        static std::vector<float> generateGGXSampleTable(int numSamples, int specularPower, int sourceTotalPixels);
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
// A temporal scaler the platform provides (MetalFX on Metal), created by
// GraphicsDevice::createTemporalUpscaler for one set of input and output textures' formats and sizes.
//
#pragma once

namespace visutwin::canvas
{
    class Texture;

    /// What a scaler is built for: the formats of the four textures and both sizes. A scaler serves
    /// textures of exactly these formats and sizes; anything else needs a new one.
    struct TemporalUpscalerDesc
    {
        const Texture* color = nullptr;
        const Texture* depth = nullptr;
        const Texture* motion = nullptr;
        const Texture* output = nullptr;
        int inputWidth = 0;
        int inputHeight = 0;
        int outputWidth = 0;
        int outputHeight = 0;
    };

    struct TemporalUpscaleInputs
    {
        /// Linear colour, jittered.
        Texture* color = nullptr;
        /// Depth buffer values, [0, 1] with 1 far.
        Texture* depth = nullptr;
        /// Per pixel, the previous frame's position of the surface minus this one's, in UV (v down),
        /// with no jitter in it; every pixel, moving camera included.
        Texture* motion = nullptr;
        Texture* output = nullptr;
        /// How far the projection moved the image this frame, in input pixels (x right, y down).
        float jitterX = 0.0f;
        float jitterY = 0.0f;
        /// The exposure the result is displayed with: the scaler blends at it.
        float exposure = 1.0f;
        /// Drop the history (first frame, a cut, a resize).
        bool reset = false;
    };

    class TemporalUpscaler
    {
    public:
        virtual ~TemporalUpscaler() = default;

        /// Records the scale into the frame, after everything recorded before it. Outside a device
        /// pass only. False when nothing was recorded.
        virtual bool encode(const TemporalUpscaleInputs& inputs) = 0;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#pragma once

#include "renderPassShaderQuad.h"

namespace visutwin::canvas
{
    class RenderPassDownsample : public RenderPassShaderQuad
    {
    public:
        struct Options
        {
            bool boxFilter = false;
            Texture* premultiplyTexture = nullptr;
            char premultiplySrcChannel = 'x';
            bool removeInvalid = false;
            // Soft-knee high pass for the first bloom downsample (Karis filter only); a separate variant,
            // so off at threshold 0.
            bool prefilter = false;
        };

        RenderPassDownsample(const std::shared_ptr<GraphicsDevice>& device, Texture* sourceTexture);
        RenderPassDownsample(const std::shared_ptr<GraphicsDevice>& device, Texture* sourceTexture,
            const Options& options);

        void setSourceTexture(Texture* value);

        bool prefilter() const { return _prefilter; }
        // Ignored unless built with `prefilter`.
        void setPrefilterThreshold(const float value) { _prefilterThreshold = value; }
        void setPrefilterKnee(const float value) { _prefilterKnee = value; }
        void execute() override;

    private:
        Texture* _sourceTexture = nullptr;
        Texture* _premultiplyTexture = nullptr;
        Options _options;
        bool _prefilter = false;
        float _prefilterThreshold = 0.0f;
        float _prefilterKnee = 0.0f;
        float _sourceInvResolution[2] = {1.0f, 1.0f};
    };
}

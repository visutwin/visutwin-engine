// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.10.2026
//
// Auto exposure as a camera frame effect: a 64-bin brightness histogram, measured at
// postResolve and read back without blocking, drives the camera's exposure scale
// (cameraExposureScale) towards showing the average as middle grey. Does nothing under tone
// mapping NONE or on a device that cannot read back. Opt in with camera->addFrameEffect.
//
#pragma once

#include <array>
#include <cstddef>
#include <memory>

#include "cameraFrameEffect.h"

namespace visutwin::canvas
{
    class RenderPass;
    class RenderTarget;

    /// The average fractional bin index of the part of `histogram` between the fractions
    /// `lowPercent` and `highPercent` of its total, or -1 when nothing lies between them.
    float meterHistogram(const float* histogram, size_t bins, float lowPercent, float highPercent);

    class AutoExposureEffect final : public CameraFrameEffect
    {
    public:
        static constexpr int kBins = 64;

        AutoExposureEffect();
        ~AutoExposureEffect() override;

        /// Exposure compensation in EV relative to middle grey.
        float compensation = 0.0f;
        /// The adaptation's limits, in EV relative to the camera's exposure.
        float minEv = -6.0f;
        float maxEv = 6.0f;
        /// Adaptation speeds: about two thirds of a change is covered in 1 / speed seconds.
        float speedDarkToLight = 3.0f;
        float speedLightToDark = 1.0f;
        /// Fractions of the screen (0-1) left out of the average at the dark and bright ends.
        float lowPercent = 0.1f;
        float highPercent = 0.9f;
        /// How much the centre of the screen counts over its edges, 0-1.
        float centerWeight = 0.5f;

        /// Enabled, and its camera tone maps (NONE applies no exposure).
        [[nodiscard]] bool active() const override;
        [[nodiscard]] bool ownsPasses() const override { return true; }
        void createPasses(const CameraFrameEffectResources& resources, CameraFrameEffectPasses& passes) override;
        void destroyPasses() override;
        void update() override;
        void frameUpdate(const CameraFrameEffectContext& context) override;
        [[nodiscard]] float cameraExposureScale() const override { return _exposureScale; }

        [[nodiscard]] float exposure() const { return _exposure; }
        /// The latest histogram read back, darkest bin first.
        [[nodiscard]] const std::array<float, kBins>& histogram() const { return _histogram; }
        [[nodiscard]] int histogramsReceived() const { return _histogramsReceived; }

        /// Adapts to the next measurement at once (for a cut); earlier histograms are ignored.
        void reset();

        /// Hands a histogram measured over `rangeMin`..`rangeMax` (log2 luminance) to the metering, as
        /// the readback does.
        void measure(const float* histogram, float rangeMin, float rangeMax, int tag);

    private:
        class Pass;
        void readHistogram();

        std::shared_ptr<Texture> _meter;
        std::shared_ptr<Texture> _rows;
        std::shared_ptr<Texture> _histogramTexture;
        std::array<std::shared_ptr<Pass>, 3> _passes{};
        Texture* _source = nullptr;
        std::shared_ptr<int> _alive = std::make_shared<int>(0);
        bool _reading = false;

        struct Uniforms
        {
            float source[4];
            float params[4];
        };
        Uniforms _uniforms{};

        std::array<float, kBins> _histogram{};
        int _histogramsReceived = 0;
        bool _hasAverage = false;
        float _averageLog2 = 0.0f;
        float _ev = 0.0f;
        bool _snap = true;
        int _measurement = 0;
        float _exposure = 1.0f;
        float _exposureScale = 1.0f;
        float _rangeMin = -8.0f;
        float _rangeMax = 8.0f;

        // Frozen by update(), clamped.
        float _minEvFrozen = -6.0f;
        float _maxEvFrozen = 6.0f;
        float _lowFrozen = 0.1f;
        float _highFrozen = 0.9f;

        // The debug view's bars and markers, as positions 0-1.
        std::array<float, kBins> _bars{};
        float _barsMin = 0.0f;
        float _barsMax = 0.0f;
        std::array<float, 4> _markers{};
    };
}

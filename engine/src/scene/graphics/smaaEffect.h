// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 15.10.2026
//
// SMAA 1x as a resolve-stage camera frame effect (smaa.slang, three passes): single-frame
// morphological anti-aliasing, no jitter or history. Defaults are the reference HIGH preset
// (threshold / maxSearchSteps / maxSearchStepsDiag / cornerRounding: LOW 0.15 / 4 / 0 / 100,
// MEDIUM 0.1 / 8 / 0 / 100, HIGH 0.1 / 16 / 8 / 25, ULTRA 0.05 / 32 / 16 / 25). Resolves after
// TAA. Debug views "smaaedges" and "smaaweights".
//
// DEVIATION: the blend pass writes the debug view into its output, since a compose chunk here
// takes no texture.
//
// Ported from the reference implementation of SMAA: Copyright (C) 2013 Jorge Jimenez, Jose I.
// Echevarria, Belen Masia, Fernando Navarro, Diego Gutierrez; MIT license
// (http://www.iryoku.com/smaa/). See NOTICE.
//
#pragma once

#include <array>
#include <memory>

#include "cameraFrameEffect.h"

namespace visutwin::canvas
{
    class RenderPassShaderQuad;

    class SmaaEffect final : public CameraFrameEffect
    {
    public:
        SmaaEffect();
        ~SmaaEffect() override;

        /// Luminance difference that makes an edge, 0-0.5; lower smooths more, texture detail included.
        float threshold = 0.1f;
        /// Steps (two pixels each) searching for a straight edge's end, 1-112.
        int maxSearchSteps = 16;
        /// Steps searching for a diagonal edge's end, 0-20; 0 disables diagonals.
        int maxSearchStepsDiag = 8;
        /// 0 keeps corners sharpest, 100 smooths them like the rest of the edge.
        float cornerRounding = 25.0f;

        [[nodiscard]] bool ownsPasses() const override { return true; }
        void createPasses(const CameraFrameEffectResources& resources, CameraFrameEffectPasses& passes) override;
        void destroyPasses() override;
        void update() override;
        void resolveScene(CameraFrameEffectScene& scene) override;
        void frameUpdate(const CameraFrameEffectContext& context) override;

        /// Available while the passes exist.
        [[nodiscard]] Texture* edgesTexture() const;
        [[nodiscard]] Texture* weightsTexture() const;
        [[nodiscard]] Texture* outputTexture() const;

        /// Created with the passes, kept for the effect's life.
        [[nodiscard]] Texture* areaTexture() const { return _areaTexture.get(); }
        [[nodiscard]] Texture* searchTexture() const { return _searchTexture.get(); }

        /// 1 / size and size; the clamped parameters (corner rounding 0-1); display exposure and debug view.
        struct Uniforms
        {
            float metrics[4];
            float params[4];
            float output[4];
        };

    private:
        class Pass;

        CameraComponent* _camera = nullptr;
        std::shared_ptr<Texture> _areaTexture;
        std::shared_ptr<Texture> _searchTexture;
        std::shared_ptr<Texture> _edges;
        std::shared_ptr<Texture> _weights;
        std::shared_ptr<Texture> _output;
        std::array<std::shared_ptr<Pass>, 3> _passes{};
        Texture* _source = nullptr;
        Uniforms _uniforms{};
    };
}

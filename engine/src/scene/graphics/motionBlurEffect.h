// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
// Motion blur as a resolve-stage camera frame effect (motion-blur.slang, five passes): each pixel
// is smeared along its surface's screen motion over the shutter, taken from the motion-vector
// map where a mesh moved and from the depth and the camera's motion elsewhere. A still frame is
// a copy. Transparents, particles, splats and moving hardware instances take the motion of the
// opaque surface behind them. Debug view "motionblur". AGENTS.md, motion blur.
//
#pragma once

#include <array>
#include <memory>

#include "cameraFrameEffect.h"

namespace visutwin::canvas
{
    class RenderTarget;

    class MotionBlurEffect final : public CameraFrameEffect
    {
    public:
        MotionBlurEffect();
        ~MotionBlurEffect() override;

        /// Fraction of the frame interval the shutter is open (0.5 a 180-degree shutter; 0 off; up to 4).
        float shutter = 0.5f;
        /// Samples along each blur, 4-64; fewer shows noise in long blurs.
        int samples = 16;
        /// The longest blur either side of a pixel, as a fraction of the scene height (4-64 pixels).
        float maxBlur = 0.03f;

        [[nodiscard]] bool active() const override { return enabled() && shutter > 0.0f; }
        [[nodiscard]] std::shared_ptr<CameraFrameEffect> cloneSettings() const override;
        [[nodiscard]] bool ownsPasses() const override { return true; }
        void createPasses(const CameraFrameEffectResources& resources, CameraFrameEffectPasses& passes) override;
        void destroyPasses() override;
        void resolveScene(CameraFrameEffectScene& scene) override;
        void frameUpdate(const CameraFrameEffectContext& context) override;

        /// Available while the passes exist.
        [[nodiscard]] Texture* velocityTexture() const { return _velocity.get(); }
        [[nodiscard]] Texture* tileTexture() const { return _tiles.get(); }
        [[nodiscard]] Texture* neighbourTexture() const { return _neighbours.get(); }
        [[nodiscard]] Texture* outputTexture() const { return _output.get(); }

        /// The longest blur in pixels, which is also the velocity tile size.
        [[nodiscard]] static int tileSize(float maxBlur, int sceneHeight);

        /// Whether the last frame found nothing moved and copied the scene.
        [[nodiscard]] bool still() const { return _still; }

        /// MotionBlurUniforms in the program.
        struct Uniforms
        {
            float previousClipFromClip[16];
            float sceneSize[4];
            float tileParams[4];
            float cameraParams[4];
            float params[4];
        };

    private:
        class Pass;

        // Works out once the camera has rendered what all five passes need.
        void beginFrame();

        CameraComponent* _camera = nullptr;
        GraphicsDevice* _device = nullptr;
        Texture* _depth = nullptr;
        std::shared_ptr<Texture> _velocity;
        std::shared_ptr<Texture> _tileRows;
        std::shared_ptr<Texture> _tiles;
        std::shared_ptr<Texture> _neighbours;
        std::shared_ptr<Texture> _output;
        std::array<std::shared_ptr<RenderTarget>, 5> _targets{};
        std::array<std::shared_ptr<Pass>, 5> _passes{};
        Texture* _source = nullptr;
        // The camera's motion-vector map of the frame being drawn, held until the next.
        std::shared_ptr<Texture> _motionMap;
        int _sceneWidth = 0;
        int _sceneHeight = 0;
        bool _still = true;
        Uniforms _uniforms{};
    };
}

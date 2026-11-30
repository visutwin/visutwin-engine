// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
// Motion blur as a camera frame effect at the RESOLVE stage: every pixel is smeared along the
// path its surface travelled on screen while the shutter was open, a fraction of the motion
// since the previous frame. What moved comes from two places: the camera's motion-vector map
// for the mesh instances that moved or deformed (RenderPassMotionVectors, which requiring
// FrameResource::MotionVectors turns on), and for everything else the scene depth and the two
// frames' view-projections, which is the camera's own motion. The depth of field, bloom and
// the composition read the blurred scene; with TAA it resolves after it.
//
// Opt-in, like any registered effect:
//
//     auto blur = std::make_shared<MotionBlurEffect>();
//     blur->shutter = 0.5f;
//     camera->addFrameEffect(blur);
//
// The blur's length follows the frame time by itself: at half the frame rate a surface moves
// twice as far between frames. A frame in which neither the camera nor any mesh instance
// moved is the scene, copied.
//
// Not blurred as moving, since the motion-vector map does not hold them: transparent draws,
// particles, splats, hardware instances moving within their buffer, the UI. They take the
// motion of the opaque surface behind them.
//
// Debug view (RenderingSettings::composeDebug): "motionblur", each pixel's velocity around mid
// grey in red and green and, in blue, how far the blur around it reaches, both as fractions of
// the longest blur.
//
// Five passes (engine/shaders/slang/programs/motion-blur.slang).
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

        /// How long the shutter is open, as a fraction of the time between two frames: 0.5 is a
        /// film camera's 180-degree shutter, 1 blurs over the whole motion since the previous
        /// frame, 0 turns the effect off. Up to 4.
        float shutter = 0.5f;
        /// The scene samples taken along each pixel's blur, 4-64. Fewer shows as noise in
        /// long blurs.
        int samples = 16;
        /// The longest blur either side of a pixel, as a fraction of the scene's height; faster
        /// motion blurs this far and no further. It costs nothing by itself, but long blurs
        /// spread the samples thinner. The reach in pixels is kept between 4 and 64.
        float maxBlur = 0.03f;

        /// Enabled and the shutter open.
        [[nodiscard]] bool active() const override { return enabled() && shutter > 0.0f; }
        [[nodiscard]] bool ownsPasses() const override { return true; }
        void createPasses(const CameraFrameEffectResources& resources, CameraFrameEffectPasses& passes) override;
        void destroyPasses() override;
        void resolveScene(CameraFrameEffectScene& scene) override;
        void frameUpdate(const CameraFrameEffectContext& context) override;

        /// The velocities, the tiles' and their neighbourhoods' longest, and the blurred scene,
        /// while the passes exist.
        [[nodiscard]] Texture* velocityTexture() const { return _velocity.get(); }
        [[nodiscard]] Texture* tileTexture() const { return _tiles.get(); }
        [[nodiscard]] Texture* neighbourTexture() const { return _neighbours.get(); }
        [[nodiscard]] Texture* outputTexture() const { return _output.get(); }

        /// The longest blur in pixels of a scene `sceneHeight` high, which is also the size of
        /// a velocity tile.
        [[nodiscard]] static int tileSize(float maxBlur, int sceneHeight);

        /// Whether the last frame the passes ran in found nothing moved, and copied the scene.
        [[nodiscard]] bool still() const { return _still; }

        /// The uniform block of the five passes (MotionBlurUniforms in the program).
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

        // What the frame's first pass works out for all five, once the camera has rendered.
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

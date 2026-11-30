// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
#include "motionBlurEffect.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "colorTarget.h"
#include "core/math/matrix4.h"
#include "framework/components/camera/cameraComponent.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "renderPassShaderQuad.h"
#include "scene/camera.h"
#include "scene/renderer/motionVectorDraw.h"

namespace visutwin::canvas
{
    namespace
    {
        // The view shows the gather pass's output, which is the view itself while it is selected
        // (see the gather variant of motion-blur.slang).
        constexpr const char* kDebugChunk =
            "float3 debugMotionblur() { return sceneTexture.SampleLevel(composeDebugUv, 0.0).rgb; }\n";

        constexpr const char* kVariants[5] = {"velocity", "tile-rows", "tile", "neighbour", "gather"};
        constexpr int kGather = 4;

        void resizeTarget(const std::shared_ptr<RenderTarget>& target, const int width, const int height)
        {
            if (target && (static_cast<int>(target->width()) != width || static_cast<int>(target->height()) != height)) {
                target->resize(std::max(width, 1), std::max(height, 1));
            }
        }
    }

    // One of the five passes: its variant of motion-blur.slang, up to three inputs, and the
    // effect's uniform block.
    class MotionBlurEffect::Pass final : public RenderPassShaderQuad
    {
    public:
        Pass(const std::shared_ptr<GraphicsDevice>& device, MotionBlurEffect* effect, const int index)
            : RenderPassShaderQuad(device), _effect(effect), _index(index)
        {
            _name = std::string("RenderPassMotionBlur-") + kVariants[index];
        }

        void setInput(const size_t slot, Texture* texture) { _inputs[slot] = texture; }

        void prepareShaders() override
        {
            if (!shader()) {
                useSlangShader("motion-blur", kVariants[_index]);
            }
        }

        void execute() override
        {
            prepareShaders();
            const auto gd = device();
            if (!gd) {
                return;
            }
            const bool precompiling = gd->precompilePass();
            if (_index == 0 && !precompiling) {
                _effect->beginFrame();
            }
            if (!shader()) {
                return;
            }
            // Nothing moved: only the gather draws, and copies the scene. A precompile draws
            // them all, for their pipelines.
            if (!precompiling && ((_index < kGather && _effect->_still) || !_inputs[0])) {
                return;
            }
            if (_index == 0) {
                _inputs[1] = _effect->_motionMap.get();
            }
            for (size_t i = 0; i < _inputs.size(); ++i) {
                setQuadTextureBinding(i, _inputs[i]);
            }
            setQuadUniforms(_effect->_uniforms);
            RenderPassShaderQuad::execute();
        }

    private:
        MotionBlurEffect* _effect = nullptr;
        int _index = 0;
        std::array<Texture*, 3> _inputs{};
    };

    MotionBlurEffect::MotionBlurEffect()
        : CameraFrameEffect("motionBlur", CameraFrameEffectOptions{.slang = kDebugChunk,
              .debugViews = {"motionblur"},
              .requiredResources = {FrameResource::Depth, FrameResource::MotionVectors}})
    {
    }

    MotionBlurEffect::~MotionBlurEffect() = default;

    int MotionBlurEffect::tileSize(const float maxBlur, const int sceneHeight)
    {
        return std::clamp(static_cast<int>(std::lround(maxBlur * static_cast<float>(sceneHeight))), 4, 64);
    }

    void MotionBlurEffect::createPasses(const CameraFrameEffectResources& resources, CameraFrameEffectPasses& passes)
    {
        GraphicsDevice* device = resources.device.get();
        if (!device) {
            return;
        }
        _device = device;
        _camera = resources.camera;
        _depth = resources.depth;

        // Sized from the scene from the first frame on; resolveScene and frameUpdate keep them
        // following it.
        Texture* scene = resources.sceneColor;
        const int width = scene ? std::max(static_cast<int>(scene->width()), 1) : 4;
        const int height = scene ? std::max(static_cast<int>(scene->height()), 1) : 4;
        const PixelFormat outputFormat = scene ? scene->format() : PixelFormat::PIXELFORMAT_RGBA16F;
        const int tile = tileSize(maxBlur, height);
        const int tilesX = (width + tile - 1) / tile;
        const int tilesY = (height + tile - 1) / tile;

        // Velocities are signed and reach 64 pixels, the depth beside them thousands of units.
        constexpr PixelFormat kVelocityFormat = PixelFormat::PIXELFORMAT_RGBA16F;
        auto velocity = createColorTarget(device, "MotionBlurVelocity", kVelocityFormat, width, height);
        auto rows = createColorTarget(device, "MotionBlurTileRows", kVelocityFormat, tilesX, height);
        auto tiles = createColorTarget(device, "MotionBlurTiles", kVelocityFormat, tilesX, tilesY);
        auto neighbours = createColorTarget(device, "MotionBlurNeighbours", kVelocityFormat, tilesX, tilesY);
        auto output = createColorTarget(device, "MotionBlurOutput", outputFormat, width, height);
        // Read by texel, never between two: a velocity filtered across a silhouette belongs to
        // neither surface. Vulkan reads a quad input through the texture's own sampler.
        for (const auto& texture : {velocity.texture, rows.texture, tiles.texture, neighbours.texture}) {
            texture->setMinFilter(FilterMode::FILTER_NEAREST);
            texture->setMagFilter(FilterMode::FILTER_NEAREST);
        }
        _velocity = velocity.texture;
        _tileRows = rows.texture;
        _tiles = tiles.texture;
        _neighbours = neighbours.texture;
        _output = output.texture;
        _targets = {velocity.target, rows.target, tiles.target, neighbours.target, output.target};

        // The four velocity targets are cleared: a frame in which nothing moved draws nothing
        // into them, and a cleared target is not loaded.
        const Color clear(0.0f, 0.0f, 0.0f, 0.0f);
        for (int i = 0; i <= kGather; ++i) {
            _passes[i] = std::make_shared<Pass>(resources.device, this, i);
            _passes[i]->init(_targets[i]);
            if (i < kGather) {
                _passes[i]->setClearColor(&clear);
            }
        }
        _passes[0]->setInput(0, _depth);
        _passes[1]->setInput(0, _velocity.get());
        _passes[2]->setInput(0, _tileRows.get());
        _passes[3]->setInput(0, _tiles.get());
        _passes[kGather]->setInput(1, _velocity.get());
        _passes[kGather]->setInput(2, _neighbours.get());

        _source = nullptr;
        _still = true;
        _sceneWidth = width;
        _sceneHeight = height;
        for (const auto& pass : _passes) {
            passes.resolve.push_back(pass);
        }
    }

    void MotionBlurEffect::destroyPasses()
    {
        _passes = {};
        _targets = {};
        _velocity.reset();
        _tileRows.reset();
        _tiles.reset();
        _neighbours.reset();
        _output.reset();
        _motionMap.reset();
        _source = nullptr;
        _depth = nullptr;
    }

    void MotionBlurEffect::resolveScene(CameraFrameEffectScene& scene)
    {
        if (!_passes[kGather] || !scene.texture) {
            return;
        }
        // The scene resolved before this effect, which can be a different texture every frame
        // (TAA's alternating history) and larger than the render (TAA upscaling).
        if (scene.texture != _source) {
            _source = scene.texture;
            _passes[kGather]->setInput(0, scene.texture);
            // The blurred scene keeps the format of the one it is made from: TAA's history is
            // a half float whatever the scene renders in, and a narrower copy of it would
            // round the whole frame.
            if (_output && _output->format() != scene.texture->format()) {
                auto output = createColorTarget(_device, "MotionBlurOutput", scene.texture->format(),
                    std::max(scene.width, 1), std::max(scene.height, 1));
                _output = output.texture;
                _targets[kGather] = output.target;
                _passes[kGather]->init(_targets[kGather]);
            }
        }
        _sceneWidth = std::max(scene.width, 1);
        _sceneHeight = std::max(scene.height, 1);

        const int tile = tileSize(maxBlur, _sceneHeight);
        const int tilesX = (_sceneWidth + tile - 1) / tile;
        const int tilesY = (_sceneHeight + tile - 1) / tile;
        resizeTarget(_targets[2], tilesX, tilesY);
        resizeTarget(_targets[3], tilesX, tilesY);
        resizeTarget(_targets[kGather], _sceneWidth, _sceneHeight);

        _uniforms.sceneSize[0] = static_cast<float>(_sceneWidth);
        _uniforms.sceneSize[1] = static_cast<float>(_sceneHeight);
        _uniforms.sceneSize[2] = 1.0f / static_cast<float>(_sceneWidth);
        _uniforms.sceneSize[3] = 1.0f / static_cast<float>(_sceneHeight);
        _uniforms.tileParams[0] = static_cast<float>(tile);
        _uniforms.tileParams[2] = static_cast<float>(tilesX);
        _uniforms.tileParams[3] = static_cast<float>(tilesY);
        _uniforms.params[0] = static_cast<float>(std::clamp(samples, 4, 64));

        scene.texture = _output.get();
    }

    void MotionBlurEffect::frameUpdate(const CameraFrameEffectContext& context)
    {
        if (!_passes[0]) {
            return;
        }
        // The velocities have the size the scene RENDERS at, the depth's and the motion-vector
        // map's; a tile takes one velocity per texel under it.
        const int renderWidth = std::max(context.renderWidth, 1);
        const int renderHeight = std::max(context.renderHeight, 1);
        resizeTarget(_targets[0], renderWidth, renderHeight);
        // A tile wide, a velocity row high.
        resizeTarget(_targets[1], static_cast<int>(_uniforms.tileParams[2]), renderHeight);
        const float texelsPerPixel = static_cast<float>(renderWidth) / static_cast<float>(_sceneWidth);
        _uniforms.tileParams[1] = std::max(std::ceil(_uniforms.tileParams[0] * texelsPerPixel), 1.0f);

        const std::string& view = _camera ? _camera->rendering().composeDebug : std::string();
        _uniforms.params[3] = view == "motionblur" ? 1.0f : 0.0f;
    }

    void MotionBlurEffect::beginFrame()
    {
        _motionMap.reset();
        _still = true;
        _uniforms.params[1] = 0.0f;
        _uniforms.params[2] = 1.0f;
        Camera* camera = _camera ? _camera->camera() : nullptr;
        if (!camera || !_device || !_depth || !_velocity) {
            return;
        }

        // The map the motion-vector pass rendered for this camera this frame, used while it
        // holds anything and matches the velocities' size.
        const int frame = _device->renderVersion();
        if (camera->motionVectorDraws(frame) > 0) {
            _motionMap = camera->motionVectorMap(frame);
            if (_motionMap && (_motionMap->width() != _velocity->width() || _motionMap->height() != _velocity->height())) {
                _motionMap.reset();
            }
        }

        // The previous frame's view-projection with both frames' jitter taken out, relative to
        // this frame's: equal to this frame's own when the camera did not move.
        const Matrix4& current = camera->viewProjectionCurrent();
        const Matrix4 previous = motionPreviousClipFromWorld(camera->viewProjectionPrevious(), camera->jitters());
        float currentElements[16];
        float previousElements[16];
        current.store(currentElements);
        previous.store(previousElements);
        bool cameraStill = true;
        for (int i = 0; i < 16; ++i) {
            const float tolerance = 1e-6f * std::max(1.0f, std::abs(currentElements[i]));
            if (!(std::abs(currentElements[i] - previousElements[i]) <= tolerance)) {
                cameraStill = false;
                break;
            }
        }

        _still = cameraStill && !_motionMap;
        (previous * camera->viewProjectionInverse()).store(_uniforms.previousClipFromClip);
        _uniforms.cameraParams[0] = camera->nearClip();
        _uniforms.cameraParams[1] = camera->farClip();
        _uniforms.cameraParams[2] = camera->projection() == ProjectionType::Orthographic ? 1.0f : 0.0f;
        _uniforms.cameraParams[3] = 0.5f * std::clamp(shutter, 0.0f, 4.0f);
        _uniforms.params[1] = _motionMap ? 1.0f : 0.0f;
        _uniforms.params[2] = _still ? 1.0f : 0.0f;
    }
}

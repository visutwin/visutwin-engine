// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.11.2026
//
#include "hiZPyramid.h"

#include <algorithm>
#include <optional>

#include <spdlog/spdlog.h>

#include "core/math/vector4.h"
#include "platform/graphics/compute.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/sceneMapHandles.h"
#include "platform/graphics/texture.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "renderPassShaderQuad.h"
#include "scene/shader-lib/slangShaders.h"

namespace visutwin::canvas
{
    namespace
    {
        struct HiZUniforms
        {
            int32_t source[4];   // xy: the source's size, z: the source level (reduce)
            int32_t target[4];   // xy: the size of the level written
        };

        // hiz-pyramid-compute's HiZComputeParams.
        struct HiZComputeParams
        {
            int32_t depth[4];   // xy: the depth's size, z: the pyramid's levels
            int32_t tiles[4];   // xy: tiles across and down, z: their number
        };

        // The level views hiz-pyramid-compute declares, and the depth texels a tile spans.
        constexpr uint32_t kComputeLevels = 14;
        constexpr uint32_t kComputeTileShift = 5;

        const char* const kLevelNames[kComputeLevels] = {"level00", "level01", "level02", "level03", "level04",
            "level05", "level06", "level07", "level08", "level09", "level10", "level11", "level12", "level13"};

        uint32_t levelCount(const uint32_t width, const uint32_t height)
        {
            uint32_t count = 1;
            while (HiZPyramidGenerator::levelSize(width, count - 1) > 1 ||
                HiZPyramidGenerator::levelSize(height, count - 1) > 1) {
                ++count;
            }
            return count;
        }

        std::shared_ptr<VertexBuffer> createUintBuffer(GraphicsDevice* device, const uint32_t count)
        {
            VertexBufferOptions options;
            options.data.assign(static_cast<size_t>(count) * sizeof(uint32_t), 0u);
            return device->createVertexBuffer(std::make_shared<VertexFormat>(4, true, false),
                static_cast<int>(count), options);
        }

        bool isDepthFormat(const PixelFormat format)
        {
            return format == PixelFormat::PIXELFORMAT_DEPTH || format == PixelFormat::PIXELFORMAT_DEPTH16 ||
                format == PixelFormat::PIXELFORMAT_DEPTHSTENCIL;
        }

        std::shared_ptr<RenderTarget> createTarget(GraphicsDevice* device, Texture* texture, const int level,
            const char* name)
        {
            RenderTargetOptions options;
            options.graphicsDevice = device;
            options.colorBuffer = texture;
            options.mipLevel = level;
            options.depth = false;
            options.samples = 1;
            options.name = name;
            return device->createRenderTarget(options);
        }
    }

    // Exposes the shader setter to the generator.
    class HiZPyramidGenerator::QuadPass final : public RenderPassShaderQuad
    {
    public:
        // Named for the GPU profiler, which times device passes by name.
        QuadPass(const std::shared_ptr<GraphicsDevice>& device, const char* name) : RenderPassShaderQuad(device)
        {
            _name = name;
        }
        using RenderPassShaderQuad::useSlangShader;

        /// Draws one level into `target` (within `viewport`, or all of it), reading `source`.
        void draw(const std::shared_ptr<RenderTarget>& target, const std::optional<Vector4>& viewport,
            Texture* source, const HiZUniforms& uniforms)
        {
            init(target);
            // The chain is the generator's: stop the backends regenerating it from the top level.
            if (const auto ops = colorOps()) {
                ops->genMipmaps = false;
            }
            setClearColor(nullptr);
            setViewport(viewport);
            setQuadTextureBinding(0, source);
            setQuadUniforms(uniforms);
            render();
        }
    };

    HiZPyramidGenerator::HiZPyramidGenerator(const std::shared_ptr<GraphicsDevice>& device)
        : _device(device),
          _depthPass(std::make_unique<QuadPass>(device, "HiZLevel0")),
          _floatPass(std::make_unique<QuadPass>(device, "HiZLevel0")),
          _reducePass(std::make_unique<QuadPass>(device, "HiZReduce")),
          _copyPass(std::make_unique<QuadPass>(device, "HiZCopy"))
    {
    }

    HiZPyramidGenerator::~HiZPyramidGenerator() = default;

    uint32_t HiZPyramidGenerator::levelSize(const uint32_t depthSize, const uint32_t level)
    {
        return std::max(depthSize >> (level + 1), 1u);
    }

    void HiZPyramidGenerator::prepareShaders()
    {
        // Where a dispatch cannot overlap the passes after it, the quad passes, which can, cost the
        // frame less.
        const bool wantCompute = _build == Build::Compute ||
            (_build == Build::Auto && _device && !_device->computeSerializesWithRenderPasses());
        if (wantCompute && !_compute && _device && _device->supportsComputeStorageLevels()) {
            if (auto shader = getOrCreateSlangShader(_device.get(), "hiz-pyramid-compute")) {
                _compute = std::make_unique<Compute>(_device.get(), shader, "HiZPyramid");
                _sourceHandle = std::make_shared<SceneDepthMapHandle>();
            }
        }
        // The quad passes only where they will run (a pyramid of more levels than the kernel
        // writes asks for them as it builds).
        if (!wantCompute || !_compute) {
            prepareQuadShaders();
        }
    }

    void HiZPyramidGenerator::prepareQuadShaders()
    {
        const std::pair<QuadPass*, const char*> variants[] = {
            {_depthPass.get(), "depth"}, {_floatPass.get(), "float"}, {_reducePass.get(), "reduce"},
            {_copyPass.get(), "copy"}};
        for (const auto& [pass, variant] : variants) {
            if (!pass->shader()) {
                pass->useSlangShader("hiz-pyramid", variant);
            }
        }
    }

    bool HiZPyramidGenerator::allocate(const uint32_t depthWidth, const uint32_t depthHeight, const bool compute)
    {
        if (_pyramid && depthWidth == _depthWidth && depthHeight == _depthHeight && compute == _pyramidForCompute) {
            return true;
        }
        _levelTargets.clear();
        _scratchTarget.reset();
        _scratch.reset();
        _pyramid.reset();
        _tiles.reset();
        _depthWidth = depthWidth;
        _depthHeight = depthHeight;
        _pyramidForCompute = compute;

        TextureOptions options;
        options.name = "HiZPyramid";
        options.width = levelSize(depthWidth, 0);
        options.height = levelSize(depthHeight, 0);
        options.format = PixelFormat::PIXELFORMAT_RG32F;
        options.mipmaps = true;
        options.minFilter = FilterMode::FILTER_NEAREST_MIPMAP_NEAREST;
        options.magFilter = FilterMode::FILTER_NEAREST;
        options.storage = compute;
        _pyramid = std::make_shared<Texture>(_device.get(), options);
        _pyramid->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        _pyramid->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        _pyramid->upload();

        if (compute) {
            // A tile's texel of level 4 each, nearest and farthest.
            const uint32_t tiles = std::max(depthWidth >> kComputeTileShift, 1u) *
                std::max(depthHeight >> kComputeTileShift, 1u);
            _tiles = createUintBuffer(_device.get(), tiles * 2);
            if (!_counter) {
                _counter = createUintBuffer(_device.get(), 1);
            }
            if (!_tiles || !_counter) {
                _pyramid.reset();
                return false;
            }
            return true;
        }

        // The targets exist first: the first target over a texture created empty recreates its image.
        const uint32_t levels = _pyramid->getNumLevels();
        _levelTargets.resize(levels);
        for (uint32_t level = 0; level < levels; ++level) {
            _levelTargets[level] = createTarget(_device.get(), _pyramid.get(), static_cast<int>(level), "HiZLevel");
            if (!_levelTargets[level]) {
                _pyramid.reset();
                return false;
            }
        }

        // Later levels go through the scratch, the size of level 1.
        if (levels > 1) {
            TextureOptions scratchOptions = options;
            scratchOptions.name = "HiZScratch";
            scratchOptions.width = levelSize(depthWidth, 1);
            scratchOptions.height = levelSize(depthHeight, 1);
            scratchOptions.mipmaps = false;
            scratchOptions.minFilter = FilterMode::FILTER_NEAREST;
            _scratch = std::make_shared<Texture>(_device.get(), scratchOptions);
            _scratch->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
            _scratch->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);
            _scratch->upload();
            _scratchTarget = createTarget(_device.get(), _scratch.get(), 0, "HiZScratchTarget");
            if (!_scratchTarget) {
                _pyramid.reset();
                return false;
            }
        }
        return true;
    }

    std::shared_ptr<Texture> HiZPyramidGenerator::generate(Texture* source)
    {
        if (!source || !_device || _device->insideRenderPass() || source->width() == 0 || source->height() == 0) {
            return nullptr;
        }
        const bool depth = isDepthFormat(source->format());
        if (!depth && source->format() != PixelFormat::PIXELFORMAT_R32F) {
            if (!_warnedSource) {
                _warnedSource = true;
                spdlog::warn("[HiZ] a pyramid is built from a depth texture or an R32F one, not pixel format {}",
                    static_cast<uint32_t>(source->format()));
            }
            return nullptr;
        }
        prepareShaders();
        const bool compute = _build != Build::Quads && _compute &&
            (_build == Build::Compute || !_device->computeSerializesWithRenderPasses()) &&
            levelCount(source->width(), source->height()) <= kComputeLevels;
        if (!allocate(source->width(), source->height(), compute)) {
            return nullptr;
        }
        _usedCompute = compute;
        if (compute) {
            return generateCompute(source) ? _pyramid : nullptr;
        }
        prepareQuadShaders();
        QuadPass* first = depth ? _depthPass.get() : _floatPass.get();
        if (!first->shader() || !_reducePass->shader() || !_copyPass->shader()) {
            return nullptr;
        }
        generateQuads(source, depth);
        return _pyramid;
    }

    bool HiZPyramidGenerator::generateCompute(Texture* source)
    {
        const uint32_t levels = _pyramid->getNumLevels();
        const int32_t tilesX = static_cast<int32_t>(std::max(_depthWidth >> kComputeTileShift, 1u));
        const int32_t tilesY = static_cast<int32_t>(std::max(_depthHeight >> kComputeTileShift, 1u));
        const HiZComputeParams params{
            {static_cast<int32_t>(_depthWidth), static_cast<int32_t>(_depthHeight), static_cast<int32_t>(levels), 0},
            {tilesX, tilesY, tilesX * tilesY, 0}};
        _compute->setUniformBlock(&params, sizeof(params));
        // Levels past the pyramid's are bound to its last; the kernel writes none of them.
        for (uint32_t level = 0; level < kComputeLevels; ++level) {
            _compute->setParameter(kLevelNames[level], _pyramid.get(), std::min(level, levels - 1));
        }
        _compute->setParameter("counter", _counter);
        _compute->setParameter("tiles", _tiles);
        _compute->setupDispatch(static_cast<uint32_t>(tilesX), static_cast<uint32_t>(tilesY), 1u);

        // The source through the scene depth slot, held only while the dispatch is recorded.
        const std::shared_ptr<Texture> held(source, [](Texture*) {});
        _sourceHandle->texture = held;
        _compute->setSceneDepthMap(_sourceHandle);
        _device->computeDispatch({_compute.get()}, "HiZPyramid");
        _sourceHandle->texture.reset();
        return true;
    }

    void HiZPyramidGenerator::generateQuads(Texture* source, const bool depth)
    {
        QuadPass* first = depth ? _depthPass.get() : _floatPass.get();

        const auto width = [&](const uint32_t level) { return static_cast<int32_t>(levelSize(_depthWidth, level)); };
        const auto height = [&](const uint32_t level) { return static_cast<int32_t>(levelSize(_depthHeight, level)); };

        // Level 0, from the depth map.
        first->draw(_levelTargets[0], std::nullopt, source,
            {{static_cast<int32_t>(_depthWidth), static_cast<int32_t>(_depthHeight), 0, 0}, {width(0), height(0), 0, 0}});

        const int32_t scratchWidth = _scratch ? static_cast<int32_t>(_scratch->width()) : 0;
        const int32_t scratchHeight = _scratch ? static_cast<int32_t>(_scratch->height()) : 0;
        for (uint32_t level = 1; level < _levelTargets.size(); ++level) {
            // The level, reduced from the one above, into the scratch's corner...
            const Vector4 viewport(0.0f, 0.0f, static_cast<float>(width(level)), static_cast<float>(height(level)));
            _reducePass->draw(_scratchTarget, viewport, _pyramid.get(),
                {{width(level - 1), height(level - 1), static_cast<int32_t>(level - 1), 0},
                    {width(level), height(level), 0, 0}});
            // ...and from there into the pyramid's own level.
            _copyPass->draw(_levelTargets[level], std::nullopt, _scratch.get(),
                {{scratchWidth, scratchHeight, 0, 0}, {width(level), height(level), 0, 0}});
        }
    }

    RenderPassHiZ::RenderPassHiZ(const std::shared_ptr<GraphicsDevice>& device,
        std::shared_ptr<SceneDepthMapHandle> depth, std::shared_ptr<HiZMapHandle> hiZ)
        : RenderPass(device), _depth(std::move(depth)), _hiZ(std::move(hiZ)), _generator(device)
    {
        _name = "HiZ";
    }

    void RenderPassHiZ::prepareShaders()
    {
        _generator.prepareShaders();
    }

    void RenderPassHiZ::execute()
    {
        if (!_depth || !_hiZ) {
            return;
        }
        // Only a depth rendered this frame, and once a frame (a camera frame may have built it already).
        const auto depth = _depth->texture.lock();
        if (!depth || _depth->renderVersion != device()->renderVersion() ||
            (_hiZ->renderVersion == device()->renderVersion() && !_hiZ->texture.expired())) {
            return;
        }
        const auto pyramid = _generator.generate(depth.get());
        if (!pyramid) {
            return;
        }
        HiZMapHandle& handle = *_hiZ;
        handle.texture = pyramid;
        handle.renderVersion = _depth->renderVersion;
        handle.depthWidth = depth->width();
        handle.depthHeight = depth->height();
        handle.levels = pyramid->getNumLevels();
        handle.cameraParams = _depth->cameraParams;
        handle.viewProjection = _depth->viewProjection;
        handle.viewProjectionInverse = _depth->viewProjectionInverse;
        handle.viewport = _depth->viewport;
    }
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
#include "gsplatGpuSorter.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

#include <spdlog/spdlog.h>

#include "core/shape/boundingBox.h"
#include "platform/graphics/compute.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/shader.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/shader-lib/slangShaders.h"

namespace visutwin::canvas
{
    namespace
    {
        constexpr const char* kVariants[6] = {"clear", "keys", "blocks", "offsets", "scatter", "bins"};
        constexpr uint32_t kBlocks = GSplatGpuSorter::kBins / GSplatGpuSorter::kBlockBins;
        // Words of one indexed indirect draw (GraphicsDevice::indirectDrawBuffer).
        constexpr uint32_t kDrawArgsWords = 5u;

        std::shared_ptr<VertexBuffer> wordBuffer(GraphicsDevice* device, const uint32_t words)
        {
            auto format = std::make_shared<VertexFormat>(static_cast<int>(sizeof(uint32_t)), true, false);
            VertexBufferOptions options;
            options.data.assign(sizeof(uint32_t) * static_cast<size_t>(words), 0);
            auto buffer = device->createVertexBuffer(format, static_cast<int>(words), options);
            if (buffer) {
                buffer->markStorageUse();
            }
            return buffer;
        }
    }

    struct GSplatGpuSorter::State
    {
        View view;
        std::shared_ptr<VertexBuffer> cursor;
        std::shared_ptr<VertexBuffer> histogram;
        std::shared_ptr<VertexBuffer> keys;
        std::shared_ptr<VertexBuffer> starts;
        std::array<std::unique_ptr<Compute>, 6> kernels;
    };

    GSplatGpuSorter::GSplatGpuSorter(GraphicsDevice* device, const uint32_t splatCount)
        : _device(device), _splatCount(splatCount)
    {
    }

    GSplatGpuSorter::~GSplatGpuSorter() = default;

    bool GSplatGpuSorter::available()
    {
        return ensureShaders();
    }

    bool GSplatGpuSorter::ensureShaders()
    {
        if (_shaders[0]) {
            return true;
        }
        if (_unavailable || !_device || !_device->supportsCompute() || _splatCount == 0) {
            _unavailable = true;
            return false;
        }
        std::array<std::shared_ptr<Shader>, 6> shaders{};
        for (size_t i = 0; i < shaders.size(); ++i) {
            shaders[i] = getOrCreateSlangShader(_device, "gsplat-sort", kVariants[i]);
            if (!shaders[i]) {
                spdlog::error("[GSplatGpuSorter] GPU sorting unavailable: the '{}' kernel could not be created",
                    kVariants[i]);
                _unavailable = true;
                return false;
            }
        }
        _shaders = std::move(shaders);
        return true;
    }

    GSplatGpuSorter::State* GSplatGpuSorter::stateFor(const Camera* camera)
    {
        if (const auto found = _states.find(camera); found != _states.end()) {
            return found->second.get();
        }
        auto state = std::make_unique<State>();
        state->view.order = wordBuffer(_device, _splatCount);
        state->keys = wordBuffer(_device, _splatCount);
        state->histogram = wordBuffer(_device, kBins + kBlocks);
        state->cursor = wordBuffer(_device, kBins);
        state->starts = wordBuffer(_device, kBins);
        if (!state->view.order || !state->keys || !state->histogram || !state->cursor || !state->starts) {
            spdlog::error("[GSplatGpuSorter] GPU sorting unavailable: a buffer could not be created");
            _unavailable = true;
            return nullptr;
        }
        const uint32_t threads[6] = {kBins + kBlocks, _splatCount, kBlocks, kBins, _splatCount, kBins};
        for (size_t i = 0; i < state->kernels.size(); ++i) {
            auto kernel = std::make_unique<Compute>(_device, _shaders[i], std::string("GSplatSort-") + kVariants[i]);
            kernel->setParameter("cursor", state->cursor);
            kernel->setParameter("histogram", state->histogram);
            kernel->setParameter("keys", state->keys);
            kernel->setParameter("order", state->view.order);
            kernel->setParameter("starts", state->starts);
            kernel->setupDispatchThreads(threads[i]);
            state->kernels[i] = std::move(kernel);
        }
        State* result = state.get();
        _states.emplace(camera, std::move(state));
        return result;
    }

    std::array<float, 2> GSplatGpuSorter::distanceRange(const BoundingBox& bounds, const Vector3& direction)
    {
        // A box's extent along a direction: its centre's distance, either side by the half
        // extents weighted by the direction's absolute components.
        const float center = bounds.center().dot(direction);
        const float reach = bounds.halfExtents().dot(direction.abs());
        return {center - reach, center + reach};
    }

    GSplatGpuSorter::Params GSplatGpuSorter::makeParams(const Matrix4& clipFromLocal, const Vector3& localDirection,
        const std::array<float, 2>& range, const uint32_t splatCount, const int slot,
        const std::array<int32_t, 4>& drawMeta)
    {
        Params params{};
        clipFromLocal.store(params.clipFromLocal);
        params.direction[0] = localDirection.getX();
        params.direction[1] = localDirection.getY();
        params.direction[2] = localDirection.getZ();
        params.direction[3] = range[0];
        const float span = std::max(range[1] - range[0], std::numeric_limits<float>::min());
        params.range[0] = static_cast<float>(kBins) / span;
        params.range[1] = kCullNdc;
        params.counts[0] = splatCount;
        params.counts[1] = kBins;
        params.counts[2] = kBlocks;
        params.counts[3] = static_cast<uint32_t>(std::max(slot, 0)) * kDrawArgsWords;
        params.draw[0] = static_cast<uint32_t>(drawMeta[0]);
        params.draw[1] = static_cast<uint32_t>(drawMeta[1]);
        params.draw[2] = static_cast<uint32_t>(drawMeta[2]);
        return params;
    }

    const GSplatGpuSorter::View* GSplatGpuSorter::sort(const Camera* camera,
        const std::shared_ptr<VertexBuffer>& splats, const Matrix4& clipFromLocal, const Vector3& localDirection,
        const BoundingBox& bounds, const std::array<int32_t, 4>& drawMeta)
    {
        if (!camera || !splats || !ensureShaders()) {
            return nullptr;
        }
        const int version = _device->renderVersion();
        // The cameras that stopped drawing the splats let go of their buffers.
        std::erase_if(_states, [version](const auto& entry) {
            return version - entry.second->view.renderVersion > kIdleFrames;
        });

        State* state = stateFor(camera);
        if (!state) {
            return nullptr;
        }
        if (state->view.renderVersion == version) {
            return &state->view;   // sorted for this camera this frame already
        }
        const auto& args = _device->indirectDrawBuffer();
        const int slot = _device->getIndirectDrawSlot();
        if (!args || slot < 0) {
            return nullptr;
        }

        Params params = makeParams(clipFromLocal, localDirection, distanceRange(bounds, localDirection), _splatCount,
            slot, drawMeta);
        std::vector<Compute*> kernels;
        kernels.reserve(state->kernels.size());
        for (const auto& kernel : state->kernels) {
            const auto dispatch = kernel->dispatchThreads();
            std::copy(dispatch.begin(), dispatch.end(), params.dispatch);
            kernel->setParameter("args", args);
            kernel->setParameter("splats", splats);
            kernel->setUniformBlock(&params, sizeof(params));
            kernels.push_back(kernel.get());
        }
        _device->computeDispatch(kernels, "gsplat-sort");

        state->view.slot = slot;
        state->view.renderVersion = version;
        return &state->view;
    }

    const GSplatGpuSorter::View* GSplatGpuSorter::viewFor(const Camera* camera, const int renderVersion) const
    {
        const auto found = _states.find(camera);
        if (found == _states.end() || found->second->view.renderVersion != renderVersion) {
            return nullptr;
        }
        return &found->second->view;
    }
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.07.2025
//
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include "Metal/Metal.hpp"
#include "metalGraphicsDevice.h"
#include "metalPipeline.h"
#include "platform/graphics/bindGroupFormat.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/pipelineCompileQueue.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/renderPipeline.h"
#include "platform/graphics/stencilParameters.h"
#include "scene/mesh.h"

namespace visutwin::canvas
{
    struct CacheEntry {
        // Written once: by the lookup that builds it, or by a compile thread, which sets
        // `ready` after it.
        std::atomic<MTL::RenderPipelineState*> pipeline{nullptr};
        std::atomic<bool> ready{false};

        // The full key, compared on a hash collision.
        std::vector<uint32_t> hashes;
    };

    /// The attachment formats a pipeline is built for, read from its render target on the
    /// render thread, so a compile thread never touches the target.
    struct MetalPipelineTargetFormats
    {
        bool backBuffer = true;
        std::array<MTL::PixelFormat, 8> colors{};
        size_t colorCount = 0;
        MTL::PixelFormat depth = MTL::PixelFormatInvalid;
        bool stencil = false;
        int samples = 1;
    };

    struct MetalBlendState
    {

    };

    class MetalRenderPipeline final : public MetalPipeline, public RenderPipelineBase
    {
    public:
        explicit MetalRenderPipeline(const MetalGraphicsDevice* device);

        ~MetalRenderPipeline();

        [[nodiscard]] MTL::RenderPipelineState* raw() const { return _pipeline; }

        [[nodiscard]] int count() const
        {
            size_t total = 0;
            for (const auto& [hash, entries] : _cache) {
                total += entries.size();
            }
            return static_cast<int>(total);
        }

        MTL::RenderPipelineState* get(const Primitive& primitive, const std::shared_ptr<VertexFormat>& vertexFormat0,
            const std::shared_ptr<VertexFormat>& vertexFormat1, int ibFormat, const std::shared_ptr<Shader>& shader,
            const std::shared_ptr<RenderTarget>& renderTarget,
            const std::vector<std::shared_ptr<MetalBindGroupFormat>>& bindGroupFormats,
            const std::shared_ptr<BlendState>& blendState, const std::shared_ptr<DepthState>& depthState,
            CullMode cullMode, bool stencilEnabled,
            const std::shared_ptr<StencilParameters>& stencilFront, const std::shared_ptr<StencilParameters>& stencilBack,
            const std::shared_ptr<VertexFormat>& instancingFormat = nullptr,
            // MetalRenderTarget::formatKey of renderTarget (0 for the back buffer), computed by
            // the caller once per bound target rather than per draw.
            uint32_t renderTargetFormatKey = 0);

        /// As get(), for a precompile pass: a pipeline the cache does not hold is built on a
        /// compile thread, and the call returns at once. A later get() of it waits for it.
        void request(const Primitive& primitive, const std::shared_ptr<VertexFormat>& vertexFormat0,
            const std::shared_ptr<VertexFormat>& vertexFormat1, int ibFormat, const std::shared_ptr<Shader>& shader,
            const std::shared_ptr<RenderTarget>& renderTarget,
            const std::vector<std::shared_ptr<MetalBindGroupFormat>>& bindGroupFormats,
            const std::shared_ptr<BlendState>& blendState,
            const std::shared_ptr<VertexFormat>& instancingFormat, uint32_t renderTargetFormatKey);

        /// As get(), for a draw that may wait out its pipeline: a built pipeline, or null while it
        /// builds on a compile thread (started here when the cache does not hold it).
        MTL::RenderPipelineState* tryGet(const Primitive& primitive, const std::shared_ptr<VertexFormat>& vertexFormat0,
            const std::shared_ptr<VertexFormat>& vertexFormat1, int ibFormat, const std::shared_ptr<Shader>& shader,
            const std::shared_ptr<RenderTarget>& renderTarget,
            const std::vector<std::shared_ptr<MetalBindGroupFormat>>& bindGroupFormats,
            const std::shared_ptr<BlendState>& blendState,
            const std::shared_ptr<VertexFormat>& instancingFormat, uint32_t renderTargetFormatKey);

        [[nodiscard]] int pendingCount() const { return _compileQueue ? _compileQueue->pending() : 0; }
        [[nodiscard]] int requestCount() const { return _requestCount; }
        void waitIdle()
        {
            if (_compileQueue) {
                _compileQueue->waitIdle();
            }
        }

    private:
        enum class LookupMode
        {
            Build,      // built here if missing; waits for one building
            Request,    // built on a compile thread if missing; always null
            TryGet      // a built one, else null, started on a compile thread if missing
        };

        MTL::RenderPipelineState* lookup(const Primitive& primitive, const std::shared_ptr<VertexFormat>& vertexFormat0,
            const std::shared_ptr<VertexFormat>& vertexFormat1, int ibFormat, const std::shared_ptr<Shader>& shader,
            const std::shared_ptr<RenderTarget>& renderTarget,
            const std::vector<std::shared_ptr<MetalBindGroupFormat>>& bindGroupFormats,
            const std::shared_ptr<BlendState>& blendState,
            const std::shared_ptr<VertexFormat>& instancingFormat, uint32_t renderTargetFormatKey, LookupMode mode);

        MetalPipelineTargetFormats targetFormatsOf(const std::shared_ptr<RenderTarget>& renderTarget) const;

        // Safe on a compile thread: reads only its arguments, the shader's library and the device.
        MTL::RenderPipelineState* create(
            const std::shared_ptr<Shader>& shader,
            const MetalPipelineTargetFormats& targetFormats,
            const BlendState& blendState,
            int vertexStride = 56,
            int instancingStride = 0
        );

        static MTL::ColorWriteMask writeMaskOf(const BlendState& blendState);
        void setBlend(MTL::RenderPipelineColorAttachmentDescriptor* colorAttachment, const BlendState& blendState);

        MTL::RenderPipelineState* _pipeline;

        // The key being looked up.
        std::vector<uint32_t> _lookupHashes;

        // The last few lookups: draws alternate between a few pipelines (a UI: image, text, image).
        // The cache never evicts, so an answer stays valid for this object's life.
        static constexpr size_t kLookupKeyWords = 15;
        static constexpr size_t kRecentLookups = 4;
        struct RecentLookup
        {
            std::array<uint32_t, kLookupKeyWords> key{};
            MTL::RenderPipelineState* pipeline = nullptr;
        };
        void rememberLookup(MTL::RenderPipelineState* pipeline);
        std::array<RecentLookup, kRecentLookups> _recentLookups;
        // The most recent entry, tried first.
        size_t _recentLookup = 0;

        std::unordered_map<uint32_t, std::vector<std::shared_ptr<CacheEntry>>> _cache;

        // request()'s compile threads, made on the first request, and how a get() waits for an
        // entry still building.
        std::unique_ptr<PipelineCompileQueue> _compileQueue;
        std::mutex _readyMutex;
        std::condition_variable _readyCondition;
        int _requestCount = 0;
        std::atomic<int> _labelId{0};

        // Mapping tables
        static const MTL::PrimitiveType primitiveTopology[5];
        static const MTL::BlendOperation blendOperation[5];
        static const MTL::BlendFactor blendFactor[17];
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Vulkan render pipelines: creation, caching and the pipeline layout.
//
#pragma once

#ifdef VISUTWIN_HAS_VULKAN

#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

#include "platform/graphics/pipelineCompileQueue.h"
#include "platform/graphics/renderPipeline.h"
#include "scene/mesh.h"

namespace visutwin::canvas
{
    class BlendState;
    class DepthState;
    class StencilParameters;
    class VulkanGraphicsDevice;
    class VulkanShader;
    class VertexFormat;
    enum class CullMode;

    /**
     * The state a pipeline is built from and keyed on. A VIEW: its pointers are read during the
     * call and not held; request() copies what its compile job needs.
     */
    struct VulkanPipelineDesc
    {
        PrimitiveType primitiveType = PRIMITIVE_TRIANGLES;
        const VertexFormat* vertexFormat = nullptr;
        const VertexFormat* instanceFormat = nullptr;
        VulkanShader* shader = nullptr;
        const BlendState* blendState = nullptr;
        const DepthState* depthState = nullptr;
        CullMode cullMode{};
        bool stencilEnabled = false;
        // Not const: a stencil state computes its key on first use.
        StencilParameters* stencilFront = nullptr;
        StencilParameters* stencilBack = nullptr;
        std::span<const VkFormat> colorFormats;
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        // Must match the pass's attachments.
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        // Selects the depth-pin skybox vertex stage.
        bool isSkybox = false;
    };

    /// The owners of a desc's shader and vertex formats, which a compile job keeps alive.
    struct VulkanPipelineOwners
    {
        std::shared_ptr<VulkanShader> shader;
        std::shared_ptr<VertexFormat> vertexFormat;
        std::shared_ptr<VertexFormat> instanceFormat;
    };

    class VulkanRenderPipeline final : public RenderPipelineBase
    {
    public:
        explicit VulkanRenderPipeline(VulkanGraphicsDevice* device);
        ~VulkanRenderPipeline() override;

        [[nodiscard]] int count() const
        {
            size_t total = 0;
            for (const auto& [hash, entries] : _cache) {
                total += entries.size();
            }
            return static_cast<int>(total);
        }

        /// The pipeline for a state, built on first use.
        VkPipeline get(const VulkanPipelineDesc& desc);

        /// For a precompile pass: builds a missing pipeline on a compile thread and returns at
        /// once; a later get() of it waits. `owners` keep the desc's shader and formats alive.
        void request(const VulkanPipelineDesc& desc, VulkanPipelineOwners owners);

        /// For a draw that may wait out its pipeline: a built pipeline, or null while it builds on
        /// a compile thread (requested here when the cache does not hold it).
        VkPipeline tryGet(const VulkanPipelineDesc& desc, VulkanPipelineOwners owners);

        /// Pipelines requested and still building.
        [[nodiscard]] int pendingCount() const { return _compileQueue ? _compileQueue->pending() : 0; }
        /// Pipelines requested to build on a compile thread so far.
        [[nodiscard]] int requestCount() const { return _requestCount; }
        void waitIdle()
        {
            if (_compileQueue) {
                _compileQueue->waitIdle();
            }
        }

        [[nodiscard]] VkPipelineLayout pipelineLayout() const { return _pipelineLayout; }
        [[nodiscard]] VkDescriptorSetLayout materialSetLayout() const { return _materialSetLayout; }
        [[nodiscard]] VkDescriptorSetLayout textureSetLayout() const { return _textureSetLayout; }
        [[nodiscard]] VkDescriptorSetLayout lightingSetLayout() const { return _lightingSetLayout; }
        [[nodiscard]] VkDescriptorSetLayout sceneSetLayout() const { return _sceneSetLayout; }
        [[nodiscard]] VkDescriptorSetLayout geometrySetLayout() const { return _geometrySetLayout; }
        [[nodiscard]] VkDescriptorSetLayout clusterSetLayout() const { return _clusterSetLayout; }
        [[nodiscard]] VkDescriptorSetLayout gpuDrivenSetLayout() const { return _gpuDrivenSetLayout; }
        /// Null without descriptor indexing; the layout then has seven sets.
        [[nodiscard]] VkDescriptorSetLayout bindlessSetLayout() const { return _bindlessSetLayout; }

    private:
        VkPipeline create(const VulkanPipelineDesc& desc);

        void createLayouts();
        void destroy() noexcept;

        VulkanGraphicsDevice* _device;
        VkPipelineLayout _pipelineLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout _materialSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout _textureSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout _lightingSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout _sceneSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout _geometrySetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout _clusterSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout _gpuDrivenSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout _bindlessSetLayout = VK_NULL_HANDLE;

        // Compared exactly on a hash hit, so a collision cannot return the wrong pipeline.
        // Fixed size: a lookup does not allocate.
        static constexpr size_t kMaxKeyColorFormats = 8;
        struct PipelineKey
        {
            std::array<uint64_t, 16 + kMaxKeyColorFormats> words{};
            uint32_t count = 0;
            bool operator==(const PipelineKey& other) const
            {
                if (count != other.count) return false;
                for (uint32_t i = 0; i < count; ++i) {
                    if (words[i] != other.words[i]) return false;
                }
                return true;
            }
        };
        struct CacheEntry
        {
            PipelineKey key;
            // Written once, then `ready` is set.
            std::atomic<VkPipeline> pipeline{VK_NULL_HANDLE};
            std::atomic<bool> ready{false};
        };
        std::unordered_map<uint64_t, std::vector<std::shared_ptr<CacheEntry>>> _cache;

        uint64_t makeKey(PipelineKey& key, const VulkanPipelineDesc& desc) const;
        std::shared_ptr<CacheEntry> find(uint64_t hash, const PipelineKey& key) const;

        // A compile job's own copy of a desc: the mutable states may change while it runs.
        struct OwnedDesc
        {
            OwnedDesc(const VulkanPipelineDesc& source, VulkanPipelineOwners sourceOwners);
            [[nodiscard]] VulkanPipelineDesc desc() const;

            VulkanPipelineDesc scalars;   // the pointers and formats are taken from the members below
            VulkanPipelineOwners owners;
            std::shared_ptr<const BlendState> blendState;
            std::shared_ptr<const DepthState> depthState;
            std::shared_ptr<StencilParameters> stencilFront;
            std::shared_ptr<StencilParameters> stencilBack;
            std::array<VkFormat, kMaxKeyColorFormats> colorFormats{};
            size_t colorFormatCount = 0;
        };

        std::unique_ptr<PipelineCompileQueue> _compileQueue;
        std::mutex _readyMutex;
        std::condition_variable _readyCondition;
        int _requestCount = 0;
    };
}

#endif // VISUTWIN_HAS_VULKAN

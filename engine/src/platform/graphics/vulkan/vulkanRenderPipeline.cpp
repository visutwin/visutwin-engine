// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//

#ifdef VISUTWIN_HAS_VULKAN

#include "vulkanRenderPipeline.h"

#include <algorithm>
#include <array>
#include "scene/materials/materialMapLanes.h"
#include <iterator>
#include "vulkanGraphicsDevice.h"
#include "vulkanShader.h"
#include "vulkanUtils.h"

#include <stdexcept>

#include "core/hash.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/stencilParameters.h"
#include "platform/graphics/shaderFeatures.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/materials/material.h"
#include "scene/mesh.h"
#include "scene/shader-lib/slangShaders.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    namespace
    {
        /// Checks the forward and shadow programs' reflected layouts against the descriptor
        /// contract: a mismatch otherwise shows only at draw time, or reads another binding.
        void validateForwardLayout()
        {
            static_assert(sizeof(VulkanLightingUBO) == 3360);
            static_assert(offsetof(MaterialUniforms, emissiveTransform1) + sizeof(float) * 4 == 224);
            // alignof is 4: the layout relies on every vec4 landing 16-aligned by construction.
            static_assert(sizeof(MaterialUniforms) % 16 == 0);

            for (const char* programName : {"forward", "shadow", "motion"}) {
                SlangBundledProgram program;
                if (!findBundledSlangProgram(programName, program)) {
                    continue;   // no bundle (the runtime compile path): nothing reflected to check
                }
                for (const auto& entry : program.entries) {
                    if (entry.stage == "vertex" && entry.pushConstantBytes != 128) {
                        throw std::runtime_error("VulkanRenderPipeline: the " + std::string(entry.name) +
                            " push block is not 128 bytes");
                    }
                    for (const auto& reflected : entry.bindings) {
                        const bool uniform = reflected.kind == SlangDescriptorKind::UniformBuffer;
                        const bool sampler = reflected.kind == SlangDescriptorKind::CombinedImageSampler;
                        const bool separateImage = reflected.kind == SlangDescriptorKind::SampledImage;
                        const bool separateSampler = reflected.kind == SlangDescriptorKind::Sampler;
                        const bool storage = reflected.kind == SlangDescriptorKind::StorageBuffer;
                        const bool validMaterial = reflected.set == 0 && uniform &&
                            ((reflected.binding == 0 && reflected.blockBytes == sizeof(MaterialUniforms)) ||
                             (reflected.binding == kBindlessLanesVulkanBinding &&
                              reflected.blockBytes == sizeof(MaterialMapLanes)));
                        const bool validLighting = reflected.set == 2 && reflected.binding == 0 && uniform &&
                            reflected.blockBytes == sizeof(VulkanLightingUBO);
                        // A set-1 binding outside kMaterialTextureBindings has no descriptor.
                        const bool validMaterialTexture = reflected.set == 1 &&
                            std::find(kMaterialTextureBindings.begin(), kMaterialTextureBindings.end(),
                                reflected.binding) != kMaterialTextureBindings.end() &&
                            (sampler || separateImage || separateSampler);
                        // A scene binding must be declared with the type the layout gives it.
                        const bool validSceneTexture = reflected.set == 3 &&
                            reflected.binding < kSceneTextureBindingCount && [&] {
                                const VkDescriptorType type = vulkanSceneDescriptorType(reflected.binding);
                                return (sampler && type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) ||
                                    (separateImage && type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) ||
                                    (separateSampler && type == VK_DESCRIPTOR_TYPE_SAMPLER);
                            }();
                        const bool validGeometry = reflected.set == 4 &&
                            ((reflected.binding < 2 && storage) ||
                             (reflected.binding == 2 && uniform && reflected.blockBytes == 80));
                        const bool validCluster = reflected.set == 5 && reflected.binding < 2 && storage;
                        // The bindless table (bindlessTable.h).
                        const bool validBindless = reflected.set == kBindlessTableVulkanSet &&
                            ((reflected.binding == 0 && separateSampler) ||
                             (reflected.binding >= 1 && reflected.binding <= 3 && separateImage));
                        if (!validMaterial && !validLighting && !validMaterialTexture && !validSceneTexture &&
                            !validGeometry && !validCluster && !validBindless) {
                            throw std::runtime_error("VulkanRenderPipeline: " + std::string(programName) + ":" +
                                std::string(entry.name) + " declares '" + std::string(reflected.name) +
                                "' at set " + std::to_string(reflected.set) + " binding " +
                                std::to_string(reflected.binding) +
                                ", which the engine descriptor contract does not have");
                        }
                    }
                }
            }
        }

        int semanticLocation(const VertexSemantic semantic)
        {
            switch (semantic) {
                case VertexSemantic::SEMANTIC_POSITION: return 0;
                case VertexSemantic::SEMANTIC_NORMAL: return 1;
                case VertexSemantic::SEMANTIC_TEXCOORD:
                case VertexSemantic::SEMANTIC_TEXCOORD0: return 2;
                case VertexSemantic::SEMANTIC_TANGENT: return 3;
                case VertexSemantic::SEMANTIC_TEXCOORD1: return 4;
                case VertexSemantic::SEMANTIC_COLOR: return 5;
                case VertexSemantic::SEMANTIC_BLENDWEIGHT: return 11;
                case VertexSemantic::SEMANTIC_BLENDINDICES: return 12;
                default:
                    break;
            }

            const int semanticValue = static_cast<int>(semantic);
            const int attr0 = static_cast<int>(VertexSemantic::SEMANTIC_ATTR0);
            const int attr15 = static_cast<int>(VertexSemantic::SEMANTIC_ATTR15);
            return semanticValue >= attr0 && semanticValue <= attr15
                ? semanticValue - attr0 : -1;
        }

        VkFormat vertexElementFormat(const VertexElement& element)
        {
            const auto count = element.componentCount;
            switch (element.dataType) {
                case VertexDataType::TYPE_FLOAT32:
                    switch (count) {
                        case 1: return VK_FORMAT_R32_SFLOAT;
                        case 2: return VK_FORMAT_R32G32_SFLOAT;
                        case 3: return VK_FORMAT_R32G32B32_SFLOAT;
                        case 4: return VK_FORMAT_R32G32B32A32_SFLOAT;
                        default: return VK_FORMAT_UNDEFINED;
                    }
                case VertexDataType::TYPE_FLOAT16:
                    switch (count) {
                        case 1: return VK_FORMAT_R16_SFLOAT;
                        case 2: return VK_FORMAT_R16G16_SFLOAT;
                        case 3: return VK_FORMAT_R16G16B16_SFLOAT;
                        case 4: return VK_FORMAT_R16G16B16A16_SFLOAT;
                        default: return VK_FORMAT_UNDEFINED;
                    }
                case VertexDataType::TYPE_INT32:
                    switch (count) {
                        case 1: return VK_FORMAT_R32_SINT;
                        case 2: return VK_FORMAT_R32G32_SINT;
                        case 3: return VK_FORMAT_R32G32B32_SINT;
                        case 4: return VK_FORMAT_R32G32B32A32_SINT;
                        default: return VK_FORMAT_UNDEFINED;
                    }
                case VertexDataType::TYPE_UINT32:
                    switch (count) {
                        case 1: return VK_FORMAT_R32_UINT;
                        case 2: return VK_FORMAT_R32G32_UINT;
                        case 3: return VK_FORMAT_R32G32B32_UINT;
                        case 4: return VK_FORMAT_R32G32B32A32_UINT;
                        default: return VK_FORMAT_UNDEFINED;
                    }
                case VertexDataType::TYPE_INT16:
                    if (element.normalized) {
                        switch (count) {
                            case 1: return VK_FORMAT_R16_SNORM;
                            case 2: return VK_FORMAT_R16G16_SNORM;
                            case 3: return VK_FORMAT_R16G16B16_SNORM;
                            case 4: return VK_FORMAT_R16G16B16A16_SNORM;
                            default: return VK_FORMAT_UNDEFINED;
                        }
                    }
                    switch (count) {
                        case 1: return VK_FORMAT_R16_SINT;
                        case 2: return VK_FORMAT_R16G16_SINT;
                        case 3: return VK_FORMAT_R16G16B16_SINT;
                        case 4: return VK_FORMAT_R16G16B16A16_SINT;
                        default: return VK_FORMAT_UNDEFINED;
                    }
                case VertexDataType::TYPE_UINT16:
                    if (element.normalized) {
                        switch (count) {
                            case 1: return VK_FORMAT_R16_UNORM;
                            case 2: return VK_FORMAT_R16G16_UNORM;
                            case 3: return VK_FORMAT_R16G16B16_UNORM;
                            case 4: return VK_FORMAT_R16G16B16A16_UNORM;
                            default: return VK_FORMAT_UNDEFINED;
                        }
                    }
                    switch (count) {
                        case 1: return VK_FORMAT_R16_UINT;
                        case 2: return VK_FORMAT_R16G16_UINT;
                        case 3: return VK_FORMAT_R16G16B16_UINT;
                        case 4: return VK_FORMAT_R16G16B16A16_UINT;
                        default: return VK_FORMAT_UNDEFINED;
                    }
                case VertexDataType::TYPE_INT8:
                    if (element.normalized) {
                        switch (count) {
                            case 1: return VK_FORMAT_R8_SNORM;
                            case 2: return VK_FORMAT_R8G8_SNORM;
                            case 3: return VK_FORMAT_R8G8B8_SNORM;
                            case 4: return VK_FORMAT_R8G8B8A8_SNORM;
                            default: return VK_FORMAT_UNDEFINED;
                        }
                    }
                    switch (count) {
                        case 1: return VK_FORMAT_R8_SINT;
                        case 2: return VK_FORMAT_R8G8_SINT;
                        case 3: return VK_FORMAT_R8G8B8_SINT;
                        case 4: return VK_FORMAT_R8G8B8A8_SINT;
                        default: return VK_FORMAT_UNDEFINED;
                    }
                case VertexDataType::TYPE_UINT8:
                    if (element.normalized) {
                        switch (count) {
                            case 1: return VK_FORMAT_R8_UNORM;
                            case 2: return VK_FORMAT_R8G8_UNORM;
                            case 3: return VK_FORMAT_R8G8B8_UNORM;
                            case 4: return VK_FORMAT_R8G8B8A8_UNORM;
                            default: return VK_FORMAT_UNDEFINED;
                        }
                    }
                    switch (count) {
                        case 1: return VK_FORMAT_R8_UINT;
                        case 2: return VK_FORMAT_R8G8_UINT;
                        case 3: return VK_FORMAT_R8G8B8_UINT;
                        case 4: return VK_FORMAT_R8G8B8A8_UINT;
                        default: return VK_FORMAT_UNDEFINED;
                    }
            }
            return VK_FORMAT_UNDEFINED;
        }

        bool hasSemantic(const VertexFormat* format, VertexSemantic semantic)
        {
            if (!format) return false;
            for (const auto& element : format->elements()) {
                if (element.semantic == semantic) return true;
            }
            return false;
        }
    }

    VulkanRenderPipeline::VulkanRenderPipeline(VulkanGraphicsDevice* device)
        : _device(device)
    {
        try {
            validateForwardLayout();
            createLayouts();
        } catch (...) {
            destroy();
            throw;
        }
    }

    VulkanRenderPipeline::~VulkanRenderPipeline()
    {
        destroy();
    }

    void VulkanRenderPipeline::destroy() noexcept
    {
        // The compile threads finish what was queued first: their entries live in the cache.
        _compileQueue.reset();
        VkDevice vk = _device->device();
        for (auto& [hash, entries] : _cache) {
            for (const auto& entry : entries) {
                if (const VkPipeline pipeline = entry->pipeline.load(); pipeline != VK_NULL_HANDLE) {
                    vkDestroyPipeline(vk, pipeline, nullptr);
                }
            }
        }
        _cache.clear();
        if (_pipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(vk, _pipelineLayout, nullptr);
            _pipelineLayout = VK_NULL_HANDLE;
        }
        if (_materialSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vk, _materialSetLayout, nullptr);
            _materialSetLayout = VK_NULL_HANDLE;
        }
        if (_textureSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vk, _textureSetLayout, nullptr);
            _textureSetLayout = VK_NULL_HANDLE;
        }
        if (_lightingSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vk, _lightingSetLayout, nullptr);
            _lightingSetLayout = VK_NULL_HANDLE;
        }
        if (_sceneSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vk, _sceneSetLayout, nullptr);
            _sceneSetLayout = VK_NULL_HANDLE;
        }
        if (_geometrySetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vk, _geometrySetLayout, nullptr);
            _geometrySetLayout = VK_NULL_HANDLE;
        }
        if (_clusterSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vk, _clusterSetLayout, nullptr);
            _clusterSetLayout = VK_NULL_HANDLE;
        }
        if (_gpuDrivenSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vk, _gpuDrivenSetLayout, nullptr);
            _gpuDrivenSetLayout = VK_NULL_HANDLE;
        }
        if (_bindlessSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(vk, _bindlessSetLayout, nullptr);
            _bindlessSetLayout = VK_NULL_HANDLE;
        }
    }

    void VulkanRenderPipeline::createLayouts()
    {
        VkDevice vk = _device->device();
        const auto createSetLayout =
            [vk](const VkDescriptorSetLayoutCreateInfo& info,
                 VkDescriptorSetLayout& layout, const char* name) {
                if (vkCreateDescriptorSetLayout(
                        vk, &info, nullptr, &layout) != VK_SUCCESS) {
                    throw std::runtime_error(
                        std::string(
                            "VulkanRenderPipeline: failed to create ") +
                        name + " descriptor set layout");
                }
            };

        // Set 0: the per-draw material block, a dynamic uniform of the ring.
        VkDescriptorSetLayoutBinding materialBinding{};
        materialBinding.binding = 0;
        materialBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        materialBinding.descriptorCount = 1;
        // Vertex too: displacement reads its scale/bias from this block.
        materialBinding.stageFlags =
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        // Binding 1: the draw's map lanes (materialMapLanes.h), also a dynamic uniform.
        VkDescriptorSetLayoutBinding lanesBinding{};
        lanesBinding.binding = kBindlessLanesVulkanBinding;
        lanesBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        lanesBinding.descriptorCount = 1;
        lanesBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        const std::array<VkDescriptorSetLayoutBinding, 2> set0Bindings{materialBinding, lanesBinding};

        VkDescriptorSetLayoutCreateInfo materialLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        materialLayoutInfo.bindingCount = static_cast<uint32_t>(set0Bindings.size());
        materialLayoutInfo.pBindings = set0Bindings.data();
        createSetLayout(
            materialLayoutInfo, _materialSetLayout, "material");

        // Set 1: the material rows only, so gaps cost no sampler (MoltenVK's 16-sampler stage
        // limit); the separate images share the sampler at 24.
        constexpr auto& textureSlots = kMaterialTextureBindings;
        std::array<VkDescriptorSetLayoutBinding, textureSlots.size()> texBindings{};
        for (uint32_t i = 0; i < texBindings.size(); i++) {
            const uint32_t binding = textureSlots[i];
            texBindings[i].binding = binding;
            texBindings[i].descriptorType =
                binding == kMaterialExtraSamplerBinding ? VK_DESCRIPTOR_TYPE_SAMPLER
                    : (vulkanMaterialBindingIsSeparateImage(binding)
                           ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                           : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
            texBindings[i].descriptorCount = 1;
            texBindings[i].stageFlags = binding == 25
                ? VK_SHADER_STAGE_VERTEX_BIT
                : (binding == 24
                       ? (VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)
                       : VK_SHADER_STAGE_FRAGMENT_BIT);
        }

        VkDescriptorSetLayoutCreateInfo textureLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        textureLayoutInfo.bindingCount = static_cast<uint32_t>(texBindings.size());
        textureLayoutInfo.pBindings = texBindings.data();
        createSetLayout(
            textureLayoutInfo, _textureSetLayout, "texture");

        // Set 2: the lighting block. The vertex stage sees it too (the grid reads the camera).
        VkDescriptorSetLayoutBinding lightingBinding{};
        lightingBinding.binding = 0;
        lightingBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        lightingBinding.descriptorCount = 1;
        lightingBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo lightingLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lightingLayoutInfo.bindingCount = 1;
        lightingLayoutInfo.pBindings = &lightingBinding;
        createSetLayout(
            lightingLayoutInfo, _lightingSetLayout, "lighting");

        // Set 3: the scene rows (shaderBindings.h). Most are separate images sharing the
        // samplers at 12-13: each combined sampler costs one of the stage's 16 sampler slots.
        std::array<VkDescriptorSetLayoutBinding, kSceneTextureBindingCount> sceneBindings{};
        for (uint32_t i = 0; i < sceneBindings.size(); ++i) {
            sceneBindings[i].binding = i;
            sceneBindings[i].descriptorType = vulkanSceneDescriptorType(i);
            sceneBindings[i].descriptorCount = 1;
            sceneBindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }

        VkDescriptorSetLayoutCreateInfo sceneLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sceneLayoutInfo.bindingCount = static_cast<uint32_t>(sceneBindings.size());
        sceneLayoutInfo.pBindings = sceneBindings.data();
        createSetLayout(
            sceneLayoutInfo, _sceneSetLayout, "scene");

        // Set 4: the skin palette and morph deltas (storage) and the morph parameters.
        std::array<VkDescriptorSetLayoutBinding, 3> geometryBindings{};
        geometryBindings[0] = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
            VK_SHADER_STAGE_VERTEX_BIT, nullptr};
        geometryBindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
            VK_SHADER_STAGE_VERTEX_BIT, nullptr};
        geometryBindings[2] = {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
            VK_SHADER_STAGE_VERTEX_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo geometryLayoutInfo{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        geometryLayoutInfo.bindingCount =
            static_cast<uint32_t>(geometryBindings.size());
        geometryLayoutInfo.pBindings = geometryBindings.data();
        createSetLayout(
            geometryLayoutInfo, _geometrySetLayout, "geometry");
        std::array<VkDescriptorSetLayoutBinding, 2> clusterBindings{};
        for (uint32_t i = 0; i < clusterBindings.size(); ++i) {
            clusterBindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        }
        VkDescriptorSetLayoutCreateInfo clusterLayoutInfo{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        clusterLayoutInfo.bindingCount = 2;
        clusterLayoutInfo.pBindings = clusterBindings.data();
        createSetLayout(
            clusterLayoutInfo, _clusterSetLayout, "cluster");

        // Set 6: particle / Gaussian-splat storage and per-draw parameters.
        std::array<VkDescriptorSetLayoutBinding, 4> gpuBindings{};
        for (uint32_t i = 0; i < 3; ++i) {
            gpuBindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                VK_SHADER_STAGE_VERTEX_BIT, nullptr};
        }
        // The parameter block reaches the fragment stage too (lit and soft particles).
        gpuBindings[3] = {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo gpuLayoutInfo{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        gpuLayoutInfo.bindingCount = static_cast<uint32_t>(gpuBindings.size());
        gpuLayoutInfo.pBindings = gpuBindings.data();
        createSetLayout(
            gpuLayoutInfo, _gpuDrivenSetLayout, "GPU-driven");

        // Set 7, the bindless table (bindlessTable.h): update-after-bind (MoltenVK backs it with
        // an argument buffer, with larger limits) and partially bound. Only with descriptor
        // indexing.
        if (_device->supportsBindlessTextures()) {
            constexpr VkShaderStageFlags kBothStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
            std::array<VkDescriptorSetLayoutBinding, 4> bindlessBindings{};
            bindlessBindings[0] = {0, VK_DESCRIPTOR_TYPE_SAMPLER, _device->bindlessSamplerCapacity(), kBothStages, nullptr};
            bindlessBindings[1] = {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, _device->bindlessTextureCapacity(), kBothStages, nullptr};
            bindlessBindings[2] = {2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kBindlessTableTextureArrayCapacity, kBothStages, nullptr};
            bindlessBindings[3] = {3, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kBindlessTableVolumeCapacity, kBothStages, nullptr};
            const VkDescriptorBindingFlags bindlessFlag =
                VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
            const std::array<VkDescriptorBindingFlags, 4> bindlessFlags{bindlessFlag, bindlessFlag, bindlessFlag, bindlessFlag};
            VkDescriptorSetLayoutBindingFlagsCreateInfo bindlessFlagsInfo{
                VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
            bindlessFlagsInfo.bindingCount = static_cast<uint32_t>(bindlessFlags.size());
            bindlessFlagsInfo.pBindingFlags = bindlessFlags.data();
            VkDescriptorSetLayoutCreateInfo bindlessLayoutInfo{
                VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            bindlessLayoutInfo.pNext = &bindlessFlagsInfo;
            bindlessLayoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
            bindlessLayoutInfo.bindingCount = static_cast<uint32_t>(bindlessBindings.size());
            bindlessLayoutInfo.pBindings = bindlessBindings.data();
            createSetLayout(bindlessLayoutInfo, _bindlessSetLayout, "bindless");
        }

        // Push constants: two mat4. The fragment stage reads the model too (refraction's scale).
        VkPushConstantRange pushRange{};
        pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        pushRange.offset = 0;
        pushRange.size = 128;

        VkDescriptorSetLayout setLayouts[] = {
            _materialSetLayout, _textureSetLayout, _lightingSetLayout,
            _sceneSetLayout, _geometrySetLayout, _clusterSetLayout,
            _gpuDrivenSetLayout, _bindlessSetLayout};
        static_assert(std::size(setLayouts) == kBindlessTableVulkanSet + 1);

        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = _bindlessSetLayout != VK_NULL_HANDLE ? kBindlessTableVulkanSet + 1 : kBindlessTableVulkanSet;
        layoutInfo.pSetLayouts = setLayouts;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushRange;
        if (vkCreatePipelineLayout(
                vk, &layoutInfo, nullptr,
                &_pipelineLayout) != VK_SUCCESS) {
            throw std::runtime_error(
                "VulkanRenderPipeline: pipeline layout creation failed");
        }
    }

    uint64_t VulkanRenderPipeline::makeKey(PipelineKey& key, const VulkanPipelineDesc& desc) const
    {
        // The state as key words, FNV-1a hashed as they are added.
        uint64_t hash = kFnv1aOffsetBasis;
        auto mix = [&](uint64_t v) {
            key.words[key.count++] = v;
            hash = fnv1aMix(hash, v);
        };
        mix(static_cast<uint64_t>(desc.primitiveType));
        mix(desc.vertexFormat ? desc.vertexFormat->renderingHash() : 0);
        mix(desc.shader ? static_cast<uint64_t>(desc.shader->id()) : 0);
        mix(desc.blendState ? desc.blendState->key() : 0);
        mix(desc.blendState ? desc.blendState->attachmentsKey() : 0);
        mix(desc.depthState ? desc.depthState->key() : 0);
        mix(static_cast<uint64_t>(desc.cullMode));
        mix(desc.stencilEnabled ? 1ull : 0ull);
        mix(desc.stencilFront ? desc.stencilFront->stateKey() : 0);
        mix(desc.stencilBack ? desc.stencilBack->stateKey() : 0);
        mix(static_cast<uint64_t>(desc.colorFormats.size()));
        for (const VkFormat colorFormat : desc.colorFormats) {
            mix(static_cast<uint64_t>(colorFormat));
        }
        mix(static_cast<uint64_t>(desc.depthFormat));
        mix(static_cast<uint64_t>(desc.samples));
        mix(desc.instanceFormat ? desc.instanceFormat->renderingHash() : 0);
        mix(desc.isSkybox ? 1ull : 0ull);
        return hash;
    }

    std::shared_ptr<VulkanRenderPipeline::CacheEntry> VulkanRenderPipeline::find(const uint64_t hash,
        const PipelineKey& key) const
    {
        if (const auto it = _cache.find(hash); it != _cache.end()) {
            for (const auto& entry : it->second) {
                if (entry->key == key) return entry;
            }
        }
        return nullptr;
    }

    VkPipeline VulkanRenderPipeline::get(const VulkanPipelineDesc& desc)
    {
        if (desc.colorFormats.size() > kMaxKeyColorFormats) {
            spdlog::error("VulkanRenderPipeline: {} colour attachments, at most {} supported",
                desc.colorFormats.size(), kMaxKeyColorFormats);
            return VK_NULL_HANDLE;
        }
        PipelineKey key;
        const uint64_t hash = makeKey(key, desc);

        if (const auto entry = find(hash, key)) {
            if (!entry->ready.load(std::memory_order_acquire)) {
                // A precompile is building it: wait rather than build it twice.
                std::unique_lock lock(_readyMutex);
                _readyCondition.wait(lock, [&entry] { return entry->ready.load(std::memory_order_acquire); });
            }
            return entry->pipeline.load(std::memory_order_acquire);
        }

        VkPipeline pipeline = create(desc);
        _device->notePipelineCreated();
        if (pipeline != VK_NULL_HANDLE) {
            auto entry = std::make_shared<CacheEntry>();
            entry->key = key;
            entry->pipeline.store(pipeline, std::memory_order_release);
            entry->ready.store(true, std::memory_order_release);
            _cache[hash].push_back(std::move(entry));
        }
        return pipeline;
    }

    VulkanRenderPipeline::OwnedDesc::OwnedDesc(const VulkanPipelineDesc& source, VulkanPipelineOwners sourceOwners)
        : scalars(source), owners(std::move(sourceOwners)), colorFormatCount(source.colorFormats.size())
    {
        auto copyOf = [](const auto* state) {
            using State = std::remove_cvref_t<decltype(*state)>;
            return state ? std::make_shared<State>(*state) : nullptr;
        };
        blendState = copyOf(source.blendState);
        depthState = copyOf(source.depthState);
        stencilFront = copyOf(source.stencilFront);
        stencilBack = copyOf(source.stencilBack);
        std::copy(source.colorFormats.begin(), source.colorFormats.end(), colorFormats.begin());
    }

    VulkanPipelineDesc VulkanRenderPipeline::OwnedDesc::desc() const
    {
        VulkanPipelineDesc result = scalars;
        result.shader = owners.shader.get();
        result.vertexFormat = owners.vertexFormat.get();
        result.instanceFormat = owners.instanceFormat.get();
        result.blendState = blendState.get();
        result.depthState = depthState.get();
        result.stencilFront = stencilFront.get();
        result.stencilBack = stencilBack.get();
        result.colorFormats = std::span<const VkFormat>(colorFormats.data(), colorFormatCount);
        return result;
    }

    VkPipeline VulkanRenderPipeline::tryGet(const VulkanPipelineDesc& desc, VulkanPipelineOwners owners)
    {
        if (desc.colorFormats.size() > kMaxKeyColorFormats) {
            return VK_NULL_HANDLE;
        }
        PipelineKey key;
        const uint64_t hash = makeKey(key, desc);
        if (const auto entry = find(hash, key)) {
            return entry->ready.load(std::memory_order_acquire)
                ? entry->pipeline.load(std::memory_order_acquire) : VK_NULL_HANDLE;
        }
        request(desc, std::move(owners));
        return VK_NULL_HANDLE;
    }

    void VulkanRenderPipeline::request(const VulkanPipelineDesc& desc, VulkanPipelineOwners owners)
    {
        if (!desc.shader || desc.colorFormats.size() > kMaxKeyColorFormats) {
            return;
        }
        PipelineKey key;
        const uint64_t hash = makeKey(key, desc);
        if (find(hash, key)) {
            return;   // built, or building
        }

        auto entry = std::make_shared<CacheEntry>();
        entry->key = key;
        _cache[hash].push_back(entry);
        if (!_compileQueue) {
            _compileQueue = std::make_unique<PipelineCompileQueue>();
        }
        ++_requestCount;
        // Counted on this thread: the device saves its pipeline cache once creations stop.
        _device->notePipelineCreated();

        // The job owns copies of everything it reads: the states may change on this thread.
        _compileQueue->submit([this, entry, owned = OwnedDesc(desc, std::move(owners))] {
            const VkPipeline pipeline = create(owned.desc());
            entry->pipeline.store(pipeline, std::memory_order_release);
            {
                const std::lock_guard lock(_readyMutex);
                entry->ready.store(true, std::memory_order_release);
            }
            _readyCondition.notify_all();
        });
    }

    VkPipeline VulkanRenderPipeline::create(const VulkanPipelineDesc& desc)
    {
        const VertexFormat* vertexFormat = desc.vertexFormat;
        const VertexFormat* instanceFormat = desc.instanceFormat;
        VulkanShader* shader = desc.shader;
        const BlendState* blendState = desc.blendState;
        const DepthState* depthState = desc.depthState;
        StencilParameters* stencilFront = desc.stencilFront;
        StencilParameters* stencilBack = desc.stencilBack;
        const std::span<const VkFormat> colorFormats = desc.colorFormats;
        const CullMode cullMode = desc.cullMode;
        const bool stencilEnabled = desc.stencilEnabled;
        const VkFormat depthFormat = desc.depthFormat;
        const VkSampleCountFlagBits samples = desc.samples;
        const bool isSkybox = desc.isSkybox;
        VkDevice vk = _device->device();

        // The instanced stage needs both a per-instance buffer and an instanced shader variant.
        const bool instanced = instanceFormat &&
            shader->instancedVertexModule() != VK_NULL_HANDLE;
        const bool useSky = isSkybox && shader->skyVertexModule() != VK_NULL_HANDLE;
        const bool usePoint = !useSky && !instanced &&
            desc.primitiveType == PRIMITIVE_POINTS &&
            hasSemantic(vertexFormat, VertexSemantic::SEMANTIC_COLOR) &&
            shader->pointVertexModule() != VK_NULL_HANDLE;
        const bool useColor = !useSky && !instanced && !usePoint &&
            hasSemantic(vertexFormat, VertexSemantic::SEMANTIC_COLOR) &&
            shader->colorVertexModule() != VK_NULL_HANDLE;
        const ShaderFeatureSet& features = shader->features();
        const bool dynamicBatch = features.test(ShaderFeature::DynamicBatch);
        const bool skinned = features.test(ShaderFeature::Skinning);
        const bool morphed = features.test(ShaderFeature::Morphing);

        // --- Shader stages ---
        // Feature words as specialization constants (vtFeatureMask<N>), in BOTH stages: the
        // vertex stage gates on them too.
        static const std::array<VkSpecializationMapEntry, kShaderFeatureWordCount>
            featureEntries = [] {
                std::array<VkSpecializationMapEntry, kShaderFeatureWordCount> entries{};
                for (uint32_t i = 0; i < kShaderFeatureWordCount; ++i) {
                    entries[i] = {i, static_cast<uint32_t>(i * sizeof(uint32_t)),
                                  sizeof(uint32_t)};
                }
                return entries;
            }();
        std::array<uint32_t, kShaderFeatureWordCount> featureData{};
        VkSpecializationInfo featureInfo{};
        if (shader->specializesFeatures()) {
            featureData = features.words();
            featureInfo.mapEntryCount = static_cast<uint32_t>(featureEntries.size());
            featureInfo.pMapEntries = featureEntries.data();
            featureInfo.dataSize = featureData.size() * sizeof(uint32_t);
            featureInfo.pData = featureData.data();
        }

        std::vector<VkPipelineShaderStageCreateInfo> stages;
        VkShaderModule vertModule = shader->vertexModule();
        if (useColor) vertModule = shader->colorVertexModule();
        if (usePoint) vertModule = shader->pointVertexModule();
        if (instanced) vertModule = shader->instancedVertexModule();
        if (useSky) vertModule = shader->skyVertexModule();
        if (morphed) vertModule = shader->morphedVertexModule();
        if (skinned) vertModule = shader->skinnedVertexModule();
        if (skinned && morphed)
            vertModule = shader->skinnedMorphedVertexModule();
        if (dynamicBatch)
            vertModule = shader->dynamicBatchVertexModule();
        if (vertModule != VK_NULL_HANDLE) {
            VkPipelineShaderStageCreateInfo vert{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            vert.stage = VK_SHADER_STAGE_VERTEX_BIT;
            vert.module = vertModule;
            vert.pName = "main";
            if (shader->specializesFeatures()) {
                vert.pSpecializationInfo = &featureInfo;
            }
            stages.push_back(vert);
        }
        // A depth-only pass drops the fragment stage: one declaring a colour output with no
        // attachment silently drops depth writes on MoltenVK. A stage that writes no colour (the
        // shadow opacity frontend, which discards) is kept.
        const bool depthOnly = colorFormats.empty();
        if ((!depthOnly || shader->depthOnlyFragment()) &&
            shader->fragmentModule() != VK_NULL_HANDLE) {
            VkPipelineShaderStageCreateInfo frag{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            frag.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            frag.module = shader->fragmentModule();
            frag.pName = "main";
            if (shader->specializesFeatures()) {
                frag.pSpecializationInfo = &featureInfo;
            }
            stages.push_back(frag);
        }

        // --- Vertex input ---
        std::vector<VkVertexInputBindingDescription> bindings;
        std::vector<VkVertexInputAttributeDescription> attributes;
        // Only the locations the vertex module reads, or validation warns; unknown: all.
        const std::optional<uint64_t> consumedLocations = shader->vertexInputLocations(vertModule);
        auto appendFormat = [&](const VertexFormat* format,
                                const uint32_t binding,
                                const VkVertexInputRate inputRate) {
            if (!format || format->size() <= 0 || format->elements().empty()) {
                spdlog::error(
                    "VulkanRenderPipeline: draw requires a vertex format with declared attributes");
                return false;
            }

            bindings.push_back(
                {binding, static_cast<uint32_t>(format->size()), inputRate});
            for (const auto& element : format->elements()) {
                const int location = semanticLocation(element.semantic);
                const VkFormat vkFormat = vertexElementFormat(element);
                if (location < 0 || vkFormat == VK_FORMAT_UNDEFINED) {
                    spdlog::error(
                        "VulkanRenderPipeline: unsupported vertex element semantic={} type={} components={}",
                        static_cast<int>(element.semantic),
                        static_cast<int>(element.dataType),
                        element.componentCount);
                    return false;
                }
                if (consumedLocations && location < 64 && !(*consumedLocations & (uint64_t{1} << location))) {
                    continue;
                }
                attributes.push_back({
                    static_cast<uint32_t>(location), binding, vkFormat, element.offset});
            }
            return true;
        };

        // Every variant of the splat program (colour, shadow) generates its vertices.
        const bool gpuDrivenVertex =
            shader->name() == "slang:particle-render" || shader->name().starts_with("slang:gsplat-render@");
        // An application's shader has no instanced variant: its one vertex stage may read the
        // per-instance attributes itself, at locations the vertex buffer does not supply.
        bool readsInstances = instanced;
        if (!readsInstances && instanceFormat && consumedLocations) {
            const auto locationsOf = [](const VertexFormat* format) {
                uint64_t mask = 0;
                for (const auto& element : format ? format->elements() : std::vector<VertexElement>{}) {
                    if (const int location = semanticLocation(element.semantic); location >= 0 && location < 64) {
                        mask |= uint64_t{1} << location;
                    }
                }
                return mask;
            };
            readsInstances = (*consumedLocations & locationsOf(instanceFormat) & ~locationsOf(vertexFormat)) != 0;
        }
        if ((!gpuDrivenVertex &&
             !appendFormat(vertexFormat, 0, VK_VERTEX_INPUT_RATE_VERTEX)) ||
            (readsInstances && !appendFormat(instanceFormat, 1, VK_VERTEX_INPUT_RATE_INSTANCE))) {
            return VK_NULL_HANDLE;
        }

        VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
        vertexInput.pVertexBindingDescriptions = bindings.data();
        vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
        vertexInput.pVertexAttributeDescriptions = attributes.data();

        // --- Input assembly ---
        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        inputAssembly.topology = vulkanMapPrimitiveType(desc.primitiveType);
        inputAssembly.primitiveRestartEnable =
            desc.primitiveType == PRIMITIVE_LINESTRIP ||
            desc.primitiveType == PRIMITIVE_TRISTRIP;

        // --- Viewport (dynamic) ---
        VkPipelineViewportStateCreateInfo viewportState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        // --- Rasterization ---
        VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterization.depthClampEnable = VK_FALSE;
        rasterization.rasterizerDiscardEnable = VK_FALSE;
        rasterization.polygonMode = VK_POLYGON_MODE_FILL;
        rasterization.cullMode = vulkanMapCullMode(cullMode);
        rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        // The bias values are dynamic state, so a draw changes them without a new pipeline.
        rasterization.depthBiasEnable = VK_TRUE;
        rasterization.lineWidth = 1.0f;

        // --- Multisample ---
        VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisampling.rasterizationSamples = samples;
        // The fragment's alpha decides the samples it covers, on a multisampled target only: a
        // single-sampled one would threshold the alpha at a half and cut the fragment out.
        multisampling.alphaToCoverageEnable = blendState && blendState->alphaToCoverage() &&
            samples != VK_SAMPLE_COUNT_1_BIT ? VK_TRUE : VK_FALSE;

        // --- Depth/stencil ---
        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        if (depthOnly) {
            // Vulkan writes depth only while the test is enabled.
            depthStencil.depthTestEnable = VK_TRUE;
            depthStencil.depthWriteEnable = VK_TRUE;
        } else if (depthState) {
            // A write without a test enables the test with an ALWAYS compare (below), since
            // Vulkan writes depth only while the test is enabled.
            depthStencil.depthTestEnable =
                (depthState->depthTest() || depthState->depthWrite()) ? VK_TRUE : VK_FALSE;
            depthStencil.depthWriteEnable = depthState->depthWrite() ? VK_TRUE : VK_FALSE;
        } else {
            depthStencil.depthTestEnable = VK_TRUE;
            depthStencil.depthWriteEnable = VK_TRUE;
        }
        // The bound DepthState's compare, in depth-only passes too: the shadow atlas's per-rect
        // clear (clearDepthRect) draws under ALWAYS. Never force LessEqual here.
        depthStencil.depthCompareOp = depthState
            ? (depthState->depthTest() || depthOnly
                ? vulkanMapStencilCompare(depthState->func())
                : VK_COMPARE_OP_ALWAYS)
            : VK_COMPARE_OP_LESS_OR_EQUAL;
        depthStencil.depthBoundsTestEnable = VK_FALSE;
        const bool hasStencil = vulkanFormatHasStencil(depthFormat);
        const bool useStencil = stencilEnabled && hasStencil &&
            (stencilFront || stencilBack);
        depthStencil.stencilTestEnable = useStencil ? VK_TRUE : VK_FALSE;
        if (useStencil) {
            const auto& effectiveFront = stencilFront ? stencilFront : stencilBack;
            const auto& effectiveBack = stencilBack ? stencilBack : stencilFront;
            const auto makeStencilState = [](const StencilParameters& parameters) {
                VkStencilOpState state{};
                state.failOp = vulkanMapStencilOperation(parameters.failOperation());
                state.passOp = vulkanMapStencilOperation(parameters.passOperation());
                state.depthFailOp = vulkanMapStencilOperation(parameters.depthFailOperation());
                state.compareOp = vulkanMapStencilCompare(parameters.compareFunction());
                state.compareMask = parameters.readMask();
                state.writeMask = parameters.writeMask();
                // Reference is dynamic so changing it does not create a pipeline.
                state.reference = 0;
                return state;
            };
            depthStencil.front = makeStencilState(*effectiveFront);
            depthStencil.back = makeStencilState(*effectiveBack);
        }

        // --- Color blend ---
        // Depth-only: zero colour attachments, to match the pass. Attachment i takes its own
        // blend state only on a device with independent blending, otherwise attachment 0's.
        const bool independent = blendState && blendState->hasAttachmentStates() &&
            _device->supportsIndependentBlending();
        const auto attachmentState = [&](const BlendState* state) {
            VkPipelineColorBlendAttachmentState attachment{};
            if (state && state->enabled()) {
                // SRC1 factors need dualSrcBlend; callers gate on supportsDualSourceBlending(),
                // so reaching here is a caller bug: warn and degrade to single source.
                const bool dualSrcOk = !state->usesDualSourceBlending() ||
                    _device->supportsDualSourceBlending();
                if (!dualSrcOk) {
                    spdlog::error("Vulkan: blend state uses dual-source factors but the device "
                        "has no dualSrcBlend support — degrading to single-source blending. "
                        "Check GraphicsDevice::supportsDualSourceBlending() before building "
                        "a BLENDMODE_SRC1_* blend state.");
                }
                const auto mapFactor = [dualSrcOk](const int factor) {
                    return vulkanMapBlendFactor(dualSrcOk ? factor : blendFactorWithoutSrc1(factor));
                };

                attachment.blendEnable = VK_TRUE;
                attachment.srcColorBlendFactor = mapFactor(state->colorSrcFactor());
                attachment.dstColorBlendFactor = mapFactor(state->colorDstFactor());
                attachment.colorBlendOp = vulkanMapBlendOp(state->colorOp());
                attachment.srcAlphaBlendFactor = mapFactor(state->alphaSrcFactor());
                attachment.dstAlphaBlendFactor = mapFactor(state->alphaDstFactor());
                attachment.alphaBlendOp = vulkanMapBlendOp(state->alphaOp());
            }
            if (!state || state->redWrite()) {
                attachment.colorWriteMask |= VK_COLOR_COMPONENT_R_BIT;
            }
            if (!state || state->greenWrite()) {
                attachment.colorWriteMask |= VK_COLOR_COMPONENT_G_BIT;
            }
            if (!state || state->blueWrite()) {
                attachment.colorWriteMask |= VK_COLOR_COMPONENT_B_BIT;
            }
            if (!state || state->alphaWrite()) {
                attachment.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
            }
            return attachment;
        };

        // The same ordered attachment list as VkRenderingInfo; unwritten ones keep their values.
        std::vector<VkPipelineColorBlendAttachmentState> blendAttachments(
            colorFormats.size(), attachmentState(blendState));
        for (size_t i = 1; independent && i < blendAttachments.size(); ++i) {
            const BlendState state = blendState->attachment(static_cast<int>(i));
            blendAttachments[i] = attachmentState(&state);
        }
        // An integer attachment cannot blend: it takes the shader's value as written.
        for (size_t i = 0; i < blendAttachments.size(); ++i) {
            if (vulkanFormatIntegerKind(colorFormats[i]) != VulkanIntegerKind::None) {
                blendAttachments[i].blendEnable = VK_FALSE;
            }
        }
        VkPipelineColorBlendStateCreateInfo colorBlend{
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlend.attachmentCount =
            static_cast<uint32_t>(blendAttachments.size());
        colorBlend.pAttachments =
            blendAttachments.empty() ? nullptr : blendAttachments.data();

        // --- Dynamic state ---
        VkDynamicState dynamicStates[] = {
            VK_DYNAMIC_STATE_VIEWPORT,
            VK_DYNAMIC_STATE_SCISSOR,
            VK_DYNAMIC_STATE_DEPTH_BIAS,
            VK_DYNAMIC_STATE_STENCIL_REFERENCE,
        };
        VkPipelineDynamicStateCreateInfo dynamicState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamicState.dynamicStateCount = 4;
        dynamicState.pDynamicStates = dynamicStates;

        // --- Dynamic rendering (Vulkan 1.3) ---
        VkPipelineRenderingCreateInfo renderingInfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        renderingInfo.colorAttachmentCount =
            static_cast<uint32_t>(colorFormats.size());
        renderingInfo.pColorAttachmentFormats =
            colorFormats.empty() ? nullptr : colorFormats.data();
        renderingInfo.depthAttachmentFormat = depthFormat;
        renderingInfo.stencilAttachmentFormat = hasStencil ? depthFormat : VK_FORMAT_UNDEFINED;

        // --- Create pipeline ---
        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.pNext = &renderingInfo;
        pipelineInfo.stageCount = static_cast<uint32_t>(stages.size());
        pipelineInfo.pStages = stages.data();
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterization;
        pipelineInfo.pMultisampleState = &multisampling;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = _pipelineLayout;
        pipelineInfo.renderPass = VK_NULL_HANDLE; // dynamic rendering

        VkPipeline pipeline = VK_NULL_HANDLE;
        // The device's cache is synchronised by Vulkan, so a compile thread may build here.
        VkResult result = vkCreateGraphicsPipelines(vk, _device->pipelineCache(), 1, &pipelineInfo, nullptr, &pipeline);
        if (result != VK_SUCCESS) {
            spdlog::error("Failed to create Vulkan graphics pipeline: {}", static_cast<int>(result));
        }
        return pipeline;
    }
}

#endif // VISUTWIN_HAS_VULKAN

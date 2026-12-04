// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 06.11.2026
//
// The bindless table: textures and samplers a Slang program indexes at run time, bound once for
// every following draw (AGENTS.md, adding a texture slot). A program declares it as ONE parameter
// block, samplers FIRST:
//
//     struct Table { SamplerState samplers[S]; Texture2D textures[T]; };
//     [[vk::binding(0, kBindlessTableVulkanSet)]]
//     ParameterBlock<Table> table : register(b<kBindlessTableMetalBufferSlot>);
//
// (plus Texture2DArray and Texture3D arrays, each its own index space). Metal: one argument
// buffer on both stages; Vulkan: samplers at binding 0, images at 1, update-after-bind. The
// arrays are SIZED: an unbounded one is a flexible array member Apple's compiler rejects. Index
// with `VT_NONUNIFORM(i)` at the indexing expression itself, or SPIR-V loses the decoration.
#pragma once

#include <cstdint>
#include <vector>

#include "textureSamplerState.h"

namespace visutwin::canvas
{
    class Texture;

    /// Past every buffer slot a draw uses, on both stages.
    inline constexpr int kBindlessTableMetalBufferSlot = 13;
    /// The eighth set, the last MoltenVK allows.
    inline constexpr uint32_t kBindlessTableVulkanSet = 7;
    /// Fixed array sizes, read into bindings.slang by generate_shader_bindings.py. Their sum must
    /// fit one Vulkan descriptor set (maxPerSetDescriptors: 1212 on MoltenVK).
    inline constexpr uint32_t kBindlessTableTextureCapacity = 1024;
    /// Metal's 2D texture array: an argument buffer is not bound by a descriptor set, and a globe's
    /// ground-level view draws more than 1024 tile images.
    inline constexpr uint32_t kBindlessTableMetalTextureCapacity = 16384;
    inline constexpr uint32_t kBindlessTableTextureArrayCapacity = 64;
    inline constexpr uint32_t kBindlessTableVolumeCapacity = 16;
    inline constexpr uint32_t kBindlessTableSamplerCapacity = 64;
    /// The per-draw map lanes: Metal buffer 14 on both stages, Vulkan set 0 binding 1.
    inline constexpr int kBindlessLanesMetalBufferSlot = 14;
    inline constexpr uint32_t kBindlessLanesVulkanBinding = 1;

    /// Entry i of each array; a null texture leaves an entry a program must not read.
    struct BindlessTableDesc
    {
        std::vector<Texture*> textures;
        std::vector<TextureSamplerState> samplers;
    };

    /// Built by GraphicsDevice::createBindlessTable. Names the textures' GPU objects as created:
    /// a texture recreated afterwards is not seen.
    class BindlessTable
    {
    public:
        virtual ~BindlessTable() = default;
    };
}

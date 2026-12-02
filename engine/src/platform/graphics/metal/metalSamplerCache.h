// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.10.2026
//
// Metal sampler states keyed on TextureSamplerState, so a material map is read through
// the sampler its own Texture describes rather than one shared repeat sampler.
//
#pragma once

#include <cstdint>
#include <unordered_map>

#include <Metal/Metal.hpp>

#include "platform/graphics/textureSamplerState.h"

namespace visutwin::canvas
{
    class Texture;

    /// Creates each distinct sampler state once and owns it until release(); nothing is
    /// evicted (the states are few), so a pointer handed out stays valid for the device's life.
    class MetalSamplerCache
    {
    public:
        MetalSamplerCache() = default;
        ~MetalSamplerCache();

        MetalSamplerCache(const MetalSamplerCache&) = delete;
        MetalSamplerCache& operator=(const MetalSamplerCache&) = delete;

        /// Binds the cache to a device and creates the default sampler. maxAnisotropy is the
        /// device's, used by every texture sampler.
        void init(MTL::Device* device, float maxAnisotropy);

        /// Releases every sampler state. Call before the device goes away.
        void release();

        /// The sampler for a texture left at its defaults: repeat, trilinear, anisotropic.
        [[nodiscard]] MTL::SamplerState* defaultSampler() const { return _defaultSampler; }

        /// A new sampler state the caller releases. `supportArgumentBuffers` lets it go into an
        /// argument buffer, counting against maxArgumentBufferSamplerCount.
        [[nodiscard]] static MTL::SamplerState* newSamplerState(MTL::Device* device,
            const TextureSamplerState& state, bool supportArgumentBuffers);

        /// The sampler for `texture`'s own state; the default sampler for null.
        [[nodiscard]] MTL::SamplerState* forTexture(const Texture* texture);

        [[nodiscard]] MTL::SamplerState* get(const TextureSamplerState& state);

    private:
        MTL::Device* _device = nullptr;
        float _maxAnisotropy = 1.0f;
        MTL::SamplerState* _defaultSampler = nullptr;
        std::unordered_map<uint64_t, MTL::SamplerState*> _samplers;
    };
}

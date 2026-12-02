// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Per-pass texture and sampler binding deduplication.
//
#pragma once

#include <array>
#include <vector>
#include <Metal/Metal.hpp>

#include "platform/graphics/shaderBindings.h"

namespace visutwin::canvas
{
    class MetalSamplerCache;
    class Texture;
    struct TextureSlot;

    /// Skips redundant fragment texture and sampler binds on the current render encoder; reset at
    /// the start of each render pass.
    class MetalTextureBinder
    {
    public:
        // Fragment sampler slots: 0 the draw's general sampler, 7-10 the forward program's scene
        // samplers, 1-2 and 3-15 the quad draws' (a material's maps take theirs from the bindless
        // table). Quad input n reads the post sampler at kQuadLinearSamplerBase + n, or the
        // nearest at kQuadPointSamplerBase + n. Mirrors generate_shader_bindings.py: change both.
        static constexpr int kQuadLinearSamplerBase = 3;
        static constexpr int kQuadInputCount = 8;
        static constexpr int kQuadPointSamplerBase = 11;
        static constexpr int kQuadPointInputs = 5;
        static constexpr int kSamplerSlotCount = 16;
        static_assert(kQuadLinearSamplerBase + kQuadInputCount <= kQuadPointSamplerBase);
        static_assert(kQuadPointSamplerBase + kQuadPointInputs == kSamplerSlotCount);
        static constexpr int kMaxTextureSlots = kMetalMaxTextureSlots;

        void bindCached(MTL::RenderCommandEncoder* encoder, int slot, Texture* texture);

        void clearCached(MTL::RenderCommandEncoder* encoder, int slot);

        void bindSamplerCached(MTL::RenderCommandEncoder* encoder, int slot, MTL::SamplerState* sampler);



        /// Binds the draw's general sampler at slot 0.
        void bindDrawSamplers(MTL::RenderCommandEncoder* encoder, MTL::SamplerState* general);

        void bindSceneTextures(MTL::RenderCommandEncoder* encoder,
            Texture* envAtlas, Texture* shadow, Texture* skyboxCubeMap,
            Texture* reflection = nullptr, Texture* reflectionDepth = nullptr,
            Texture* ssao = nullptr, Texture* areaLightLut1 = nullptr, Texture* areaLightLut2 = nullptr,
            Texture* sceneColor = nullptr, Texture* reflectionProbeCube = nullptr,
            Texture* sceneDepthGrab = nullptr);

        /// Input n at fragment texture n (scene slots 8-11 are rebound by the next forward draw).
        void bindQuadTextures(MTL::RenderCommandEncoder* encoder,
            const std::array<Texture*, kQuadTextureInputs>& quadBindings);

        /// Spot shadow maps at slots 11 and 12.
        void bindLocalShadowTextures(MTL::RenderCommandEncoder* encoder,
            Texture* shadow0, Texture* shadow1);

        /// Omni shadow cubes at slots 15 and 16.
        void bindOmniShadowTextures(MTL::RenderCommandEncoder* encoder,
            Texture* cube0, Texture* cube1);

        /// Light cookies: 2D (spot) at slots 27-28, cubemap (omni) at 29-30.
        void bindCookieTextures(MTL::RenderCommandEncoder* encoder,
            Texture* cookie2D0, Texture* cookie2D1, Texture* cookieCube0, Texture* cookieCube1);

        /// After the first draw in a pass.
        void markClean() { _dirty = false; }

        /// Must be called at the start of each render pass.
        void resetPassState();

    private:
        std::array<Texture*, kMaxTextureSlots> _boundTextures{};
        bool _dirty = true;
        std::array<MTL::SamplerState*, kSamplerSlotCount> _boundSamplers{};
    };
}

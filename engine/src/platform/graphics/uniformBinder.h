// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Base of the backends' uniform binders: the per-pass lighting block and deduplication state.
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "platform/graphics/lightingBlock.h"

namespace visutwin::canvas
{
    class Material;
    class Texture;

    /**
     * Holds the per-pass LightingBlock (filled by packLightingBlock) and deduplication state;
     * backends submit it.
     */
    class UniformBinder
    {
    public:
        virtual ~UniformBinder() = default;

        using LightingUniforms = LightingBlock;

        // ---------------------------------------------------------------
        // Per-pass lifecycle
        // ---------------------------------------------------------------

        virtual void resetPassState() = 0;

        // ---------------------------------------------------------------
        // Queries
        // ---------------------------------------------------------------

        [[nodiscard]] virtual bool isMaterialChanged(const Material* mat) const = 0;

        [[nodiscard]] virtual Texture* envAtlasTexture() const = 0;
        [[nodiscard]] virtual Texture* skyboxCubeMapTexture() const = 0;
        [[nodiscard]] virtual Texture* reflectionProbeCubeTexture() const { return nullptr; }
        [[nodiscard]] virtual Texture* shadowTexture() const = 0;
        [[nodiscard]] virtual Texture* localShadowTexture0() const = 0;
        [[nodiscard]] virtual Texture* localShadowTexture1() const = 0;
        [[nodiscard]] virtual Texture* omniShadowCube0() const = 0;
        [[nodiscard]] virtual Texture* omniShadowCube1() const = 0;
        // Cookies: 2D for spot, cube for omni, two slots each.
        [[nodiscard]] virtual Texture* cookieTexture2D0() const { return nullptr; }
        [[nodiscard]] virtual Texture* cookieTexture2D1() const { return nullptr; }
        [[nodiscard]] virtual Texture* cookieTextureCube0() const { return nullptr; }
        [[nodiscard]] virtual Texture* cookieTextureCube1() const { return nullptr; }


        [[nodiscard]] const LightingUniforms& lightingUniforms() const { return _lightingUniforms; }

    protected:
        LightingUniforms _lightingUniforms;
    };

    // Copied to the GPU as is; the layout is locked in lightingBlock.h.
    static_assert(std::is_trivially_copyable_v<UniformBinder::LightingUniforms>);
    static_assert(sizeof(UniformBinder::LightingUniforms) % 16 == 0);
    static_assert(offsetof(UniformBinder::LightingUniforms, lights) == 48);
}

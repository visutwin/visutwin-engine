// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// The compose effects of a camera frame turned into the compose pass's inputs: the generated
// compose-effects.slang and the uniforms' layout in ComposeUniforms::effectData. No device.
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace visutwin::canvas
{
    class CameraFrameEffect;

    struct ComposeEffectsBuild
    {
        /// Empty when no effect is composed: the tree's identity file (and the bundled program) is used.
        std::string source;

        /// The effects composed, in the order they apply within each slot.
        std::vector<const CameraFrameEffect*> effects;

        /// View i is debug mode kComposeDebugFirstEffect + i.
        std::vector<std::string> debugViews;

        /// Whether a composed effect requires the scene depth (getLinearScreenDepth).
        bool requiresDepth = false;

        /// Where each uniform's rows start in effectData.
        struct Placement
        {
            const CameraFrameEffect* effect = nullptr;
            size_t uniform = 0;   // index into effect->uniforms()
            int row = 0;
        };
        std::vector<Placement> placements;

        /// The quad input each texture uniform is bound at (kComposeFirstEffectInput up).
        struct TexturePlacement
        {
            const CameraFrameEffect* effect = nullptr;
            size_t uniform = 0;   // index into effect->textureUniforms()
            int input = 0;
        };
        std::vector<TexturePlacement> texturePlacements;

        /// Effects left out, and why (out of uniform rows, an empty chunk).
        std::vector<std::string> errors;
    };

    /// The composition of the camera's `effects`: the active ones with a slot and chunk, and one
    /// with no slot whose debug views include `debugView`.
    ComposeEffectsBuild buildComposeEffects(const std::vector<std::shared_ptr<CameraFrameEffect>>& effects,
        const std::string& debugView = {});

    /// The compose pass's inputs the effects' textures take: 8 up to the last quad input.
    inline constexpr int kComposeFirstEffectInput = 8;

    /// Writes the effects' current uniform values into `rows` at the build's placements.
    void packComposeEffectData(const ComposeEffectsBuild& build, float (*rows)[4]);

    /// The debug mode for a view name: built-in or the build's; kComposeDebugMissing when nothing
    /// provides it, kComposeDebugNone for an empty name.
    uint32_t composeDebugMode(const std::string& view, const ComposeEffectsBuild& build);
}

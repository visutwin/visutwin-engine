// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.11.2026
//
// The camera distances at which a mesh instance is drawn (MeshInstance::setVisibilityRange),
// measured to the centre of its world bounds, with dithered fade bands. Levels of detail are
// instances whose bands meet: they draw complementary dither halves, so every pixel once; a
// zero-width band is a hard switch.
//
#pragma once

#include <limits>

namespace visutwin::canvas
{
    struct VisibilityRange
    {
        static constexpr float kInfinity = std::numeric_limits<float>::infinity();

        float fadeInStart = 0.0f;
        float fadeInEnd = 0.0f;
        float fadeOutStart = kInfinity;
        float fadeOutEnd = kInfinity;
        /// Hardware-instanced meshes: each instance is measured and faded from its own origin in
        /// the vertex stage.
        bool perInstance = false;

        /// Whether the range hides the instance at any distance (the default does not).
        bool limits() const { return fadeInEnd > 0.0f || fadeOutStart < kInfinity; }

        /**
         * 1 drawn whole, 0 hidden, and inside a band the drawn fraction f, signed: f fading out,
         * -f fading in (complementary dither halves). The fade-out band wins where bands overlap.
         */
        float fadeAt(const float distance) const
        {
            if (distance >= fadeOutEnd) {
                return 0.0f;
            }
            if (distance >= fadeOutStart) {
                return (fadeOutEnd - distance) / (fadeOutEnd - fadeOutStart);
            }
            if (distance < fadeInStart) {
                return 0.0f;
            }
            if (distance < fadeInEnd) {
                const float f = (distance - fadeInStart) / (fadeInEnd - fadeInStart);
                return f > 0.0f ? -f : 0.0f;
            }
            return 1.0f;
        }

        bool operator==(const VisibilityRange&) const = default;
    };

    /// What a visibility range does to a mesh instance seen from one viewer.
    struct VisibilityState
    {
        /// The whole instance's fade (fadeAt); read only while `perInstance` is false.
        float fade = 1.0f;
        /// Each instance decides for itself in the vertex stage (VT_FEATURE_LOD_FADE_INSTANCED).
        bool perInstance = false;

        bool hidden() const { return !perInstance && fade == 0.0f; }
    };

    /// A per-instance range over instances `nearest` to `farthest` from the viewer: hidden or
    /// whole when the whole interval is, otherwise decided per instance.
    inline VisibilityState perInstanceVisibility(const VisibilityRange& range, const float nearest,
        const float farthest)
    {
        if (farthest < range.fadeInStart || nearest >= range.fadeOutEnd) {
            return {0.0f, false};
        }
        if (nearest >= range.fadeInEnd && farthest < range.fadeOutStart) {
            return {1.0f, false};
        }
        return {1.0f, true};
    }

    /// Whether a fade value draws only part of the instance (the dithered variant).
    constexpr bool visibilityFadePartial(const float fade) { return fade != 0.0f && fade != 1.0f; }
}

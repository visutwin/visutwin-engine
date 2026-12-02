// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.10.2026
//
#pragma once

#include <cstdint>
#include <limits>
#include <string_view>

#include "render2d.h"

namespace visutwin::canvas
{
    struct FontGlyph;
    struct FontResource;

    /**
     * The performance HUD's text: places glyphs as Render2d quads, ellipsised to a width.
     * REGULAR for labels, BOLD for figures; both MSDF fonts whose digits share one advance.
     * Glyphs past page 1, or missing, draw as '?'. Sizes are font sizes in points.
     *
     * DEVIATION: drawn from the two MSDF fonts the application passes, where upstream
     * rasterises system fonts.
     */
    class MiniStatsText
    {
    public:
        enum class Style : uint8_t
        {
            Regular = 0,
            Bold = 1
        };

        static constexpr float kDefaultRegularSize = 11.0f;
        static constexpr float kDefaultBoldSize = 14.0f;

        MiniStatsText(const FontResource* regular, const FontResource* bold,
                      float regularSize = kDefaultRegularSize, float boldSize = kDefaultBoldSize);

        /// Both fonts are present, MSDF and have a page.
        [[nodiscard]] bool valid() const { return _valid; }

        /// The advance of `text` (UTF-8) in points.
        [[nodiscard]] float measure(std::string_view text, Style style) const;

        /**
         * Places `text` from `x` on `baseline` and returns the width taken, at most `maxWidth`;
         * a wider text is cut to fit an ellipsis.
         */
        float render(Render2d& renderer, std::string_view text, float x, float baseline, Style style,
                     uint32_t color, float maxWidth = std::numeric_limits<float>::infinity()) const;

        /// The four font pages, with `graph` as the history texture.
        [[nodiscard]] Render2dMaterial::Textures textures(Texture* graph) const;
        /// Gives the renderer the fonts' MSDF range and page sizes.
        void applyMsdf(Render2d& renderer) const;

    private:
        struct Face
        {
            const FontResource* font = nullptr;
            float scale = 1.0f;           // size / 32
            const FontGlyph* fallback = nullptr;
            float ellipsisAdvance = 0.0f;
        };

        [[nodiscard]] const Face& face(Style style) const { return style == Style::Bold ? _bold : _regular; }
        /// The glyph for `code`, or the fallback when it is missing or on an unbound page.
        [[nodiscard]] const FontGlyph* glyph(const Face& face, char32_t code) const;
        void renderRun(Render2d& renderer, std::u32string_view text, float x, float baseline, Style style,
                       uint32_t color, float limit) const;

        Face _regular;
        Face _bold;
        bool _valid = false;
    };
}

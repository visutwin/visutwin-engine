// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.09.2026
//
// Text layout on the fonts' metrics (AGENTS.md, UI text), in two pure steps so an element knows
// its size without building geometry: measureText breaks lines (at '\n' / '\r' and greedily at
// words) and measures the block, placeText positions the glyphs. Symbols are CODE POINTS; a
// character the font lacks takes the space's glyph. DEVIATION: upstream splits grapheme-like
// symbols; a combining sequence here is several symbols.
//
#pragma once

#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "core/math/vector2.h"

namespace visutwin::canvas
{
    struct FontResource;

    /// Font units per em.
    inline constexpr float kFontUnitsPerEm = 32.0f;

    struct TextLine
    {
        /// Symbols (code points) [begin, end), the line break itself excluded.
        size_t begin = 0;
        size_t end = 0;
        /// Without trailing whitespace, except on the last line.
        float width = 0.0f;
        /// The word gaps justification may widen; 0 for a line ended by a break, the last line
        /// and a word broken mid-word.
        int gaps = 0;
    };

    struct TextMeasure
    {
        std::vector<TextLine> lines;
        float width = 0.0f;
        float height = 0.0f;
        float scale = 1.0f;      // fontSize / 32
        float lineStep = 0.0f;   // lineHeight
        float fontMinY = 0.0f;   // the font's glyph-bounds extent, scaled
        float fontMaxY = 0.0f;
        float spacing = 1.0f;
        float letterGap = 0.0f;  // letterSpacing x fontSize
    };

    struct PlacedGlyph
    {
        size_t symbol = 0;
        int page = 0;
        float x0 = 0.0f;
        float y0 = 0.0f;   // bottom
        float x1 = 0.0f;
        float y1 = 0.0f;   // top
        float u0 = 0.0f;
        float v0 = 0.0f;   // at the top, v from the atlas top
        float u1 = 0.0f;
        float v1 = 0.0f;   // at the bottom
    };

    /// UTF-8 to code points; a malformed sequence becomes one U+FFFD per offending byte.
    std::u32string decodeUtf8(std::string_view text);

    /// `maxLines` (negative for none): the rest of the text runs on in the last line. Only for
    /// text that wraps.
    TextMeasure measureText(const FontResource& font, const std::u32string& symbols, float fontSize, float lineHeight,
                            float maxLineWidth = std::numeric_limits<float>::infinity(), float spacing = 1.0f,
                            int maxLines = -1, float letterSpacing = 0.0f);

    /// `justify` widens a line's word gaps to both edges, ignoring `horizontalAlign`.
    std::vector<PlacedGlyph> placeText(const FontResource& font, const std::u32string& symbols, const TextMeasure& measure,
                                       float boxWidth, float boxHeight, const Vector2& pivot,
                                       float horizontalAlign, float verticalAlign, bool justify = false);

    /// The same, from UTF-8.
    inline TextMeasure measureText(const FontResource& font, const std::string& text, const float fontSize,
                                   const float lineHeight,
                                   const float maxLineWidth = std::numeric_limits<float>::infinity(),
                                   const float spacing = 1.0f)
    {
        return measureText(font, decodeUtf8(text), fontSize, lineHeight, maxLineWidth, spacing);
    }
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.09.2026
//
// Text markup: `[name]...[/name]` and `[name="value" attr="value"]...[/name]` tags; an inner tag
// overrides an outer one of the same name, and `\[` escapes a bracket. An error returns the
// text AS WRITTEN with no tags. Symbols are BYTES (the element maps each code point to its first).
//
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace visutwin::canvas
{
    struct MarkupTag
    {
        /// `[name="value"]`; null for a bare `[name]`.
        std::optional<std::string> value;
        std::map<std::string, std::string> attributes;
    };

    /// The tags over one symbol, by name.
    using MarkupTags = std::map<std::string, MarkupTag>;

    struct MarkupResult
    {
        /// The visible text, tags removed (the input unchanged on an error).
        std::string symbols;
        /// Per symbol, its tags or null. EMPTY without tags or on an error.
        std::vector<std::optional<MarkupTags>> tags;
        std::string error;
    };

    MarkupResult evaluateMarkup(const std::string& text);
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.12.2026
//
// The look of the widget kit: fonts, colours and sizes. Sizes are in screen units, which are
// window points on the kit's own screen (WidgetKit::createScreen).
//
#pragma once

#include <array>

#include "core/math/color.h"

namespace visutwin::canvas
{
    struct FontResource;
}

namespace visutwin::canvas::ui
{
    struct Theme
    {
        /// Borrowed; must outlive every widget. The bold font falls back to the regular one.
        FontResource* font = nullptr;
        FontResource* boldFont = nullptr;

        int fontSize = 13;
        int titleFontSize = 13;

        /// Inside a panel's edges.
        float padding = 8.0f;
        /// Between the widgets of a column or a row.
        float spacing = 5.0f;
        /// The height of a button, checkbox, slider or progress bar.
        float rowHeight = 20.0f;
        float titleHeight = 22.0f;
        float cornerRadius = 4.0f;
        float panelWidth = 240.0f;
        /// The width a slider or progress bar takes in a row, where nothing stretches it.
        float rowFieldWidth = 120.0f;

        Color panel = Color(0.09f, 0.10f, 0.12f, 1.0f);
        float panelOpacity = 0.92f;
        Color titleBar = Color(0.16f, 0.29f, 0.48f, 1.0f);
        Color titleText = Color(0.95f, 0.96f, 0.98f, 1.0f);
        /// The background of a button, box, track or bar.
        Color field = Color(0.20f, 0.25f, 0.33f, 1.0f);
        Color fieldHover = Color(0.26f, 0.36f, 0.50f, 1.0f);
        Color fieldActive = Color(0.26f, 0.45f, 0.70f, 1.0f);
        /// A check, a radio dot, a slider's handle, a progress bar's fill.
        Color accent = Color(0.26f, 0.59f, 0.98f, 1.0f);
        Color text = Color(0.92f, 0.93f, 0.95f, 1.0f);
        Color mutedText = Color(0.55f, 0.58f, 0.64f, 1.0f);
        Color separator = Color(0.30f, 0.33f, 0.40f, 1.0f);

        /// A chart's plot area, its grid lines (the alpha is their opacity) and its text size.
        Color plotBackground = Color(0.05f, 0.07f, 0.13f, 1.0f);
        float plotOpacity = 0.6f;
        Color grid = Color(0.55f, 0.6f, 0.7f, 0.18f);
        int chartFontSize = 11;
        /// The colours a chart gives series added without one (Chart::nextColor), in turn.
        std::array<Color, 6> seriesColors = {Color(0.26f, 0.59f, 0.98f, 1.0f), Color(0.95f, 0.6f, 0.2f, 1.0f),
                                             Color(0.3f, 0.8f, 0.45f, 1.0f), Color(0.9f, 0.35f, 0.4f, 1.0f),
                                             Color(0.7f, 0.5f, 0.95f, 1.0f), Color(0.3f, 0.8f, 0.85f, 1.0f)};

        FontResource* bold() const { return boldFont ? boldFont : font; }
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
#pragma once

#include <cstdint>

namespace visutwin::canvas
{
    /// The Hillaire atmosphere's tables for the camera drawn: the bindless lanes of the
    /// transmittance, sky-view and aerial-perspective tables (0 where absent), and the aerial
    /// volume's depth in metres and the metres in a world unit.
    struct AtmosphereLutBinding
    {
        uint32_t lanes[4] = {};
        float aerial[4] = {32000.0f, 1.0f, 0.0f, 0.0f};

        bool operator==(const AtmosphereLutBinding&) const = default;
    };
}

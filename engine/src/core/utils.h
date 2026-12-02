// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 14.11.2025
//
#pragma once

#include <cstdint>

#include <bitset>

namespace visutwin::canvas
{
    using BitPacking = std::bitset<32>;

    /**
     * A 32-bit FNV-1a-based hash of an array of 32-bit integers.
     */
    uint32_t hash32Fnv1a(const uint32_t* array, size_t length);
}

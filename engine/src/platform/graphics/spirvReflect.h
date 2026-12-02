// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.10.2026
//
// Minimal SPIR-V reflection: the input locations a stage reads (a pipeline declares only those
// vertex attributes) and a compute entry's workgroup size.
//
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

namespace visutwin::canvas
{
    /// A bit per Location (0-63) of the module's Input variables, built-ins excluded. Empty when
    /// the words are not a well-formed module.
    [[nodiscard]] inline std::optional<uint64_t> spirvInputLocations(const uint32_t* words, const size_t count)
    {
        // Header: five words; word count in each instruction's high half, opcode in the low.
        constexpr uint32_t kOpDecorate = 71;
        constexpr uint32_t kOpVariable = 59;
        constexpr uint32_t kDecorationLocation = 30;
        constexpr uint32_t kStorageClassInput = 1;
        if (!words || count <= 5 || words[0] != 0x07230203u) {
            return std::nullopt;
        }
        std::unordered_map<uint32_t, uint32_t> locations;
        uint64_t mask = 0;
        for (size_t i = 5; i < count;) {
            const uint32_t wordCount = words[i] >> 16;
            const uint32_t opcode = words[i] & 0xFFFFu;
            if (wordCount == 0 || i + wordCount > count) {
                return std::nullopt;
            }
            if (opcode == kOpDecorate && wordCount >= 4 && words[i + 2] == kDecorationLocation) {
                locations[words[i + 1]] = words[i + 3];
            } else if (opcode == kOpVariable && wordCount >= 4 && words[i + 3] == kStorageClassInput) {
                if (const auto it = locations.find(words[i + 2]); it != locations.end() && it->second < 64) {
                    mask |= uint64_t{1} << it->second;
                }
            }
            i += wordCount;
        }
        return mask;
    }

    /// The compute entry's LocalSize; zero when absent or not SPIR-V (LocalSizeId is not resolved).
    [[nodiscard]] inline std::array<uint32_t, 3> spirvComputeLocalSize(const uint32_t* words, const size_t count)
    {
        // OpExecutionMode 16; LocalSize is mode 17 with x, y, z literals.
        constexpr uint32_t kOpExecutionMode = 16;
        constexpr uint32_t kExecutionModeLocalSize = 17;
        if (!words || count <= 5 || words[0] != 0x07230203u) {
            return {};
        }
        for (size_t i = 5; i < count;) {
            const uint32_t wordCount = words[i] >> 16;
            const uint32_t opcode = words[i] & 0xFFFFu;
            if (wordCount == 0 || i + wordCount > count) {
                return {};
            }
            if (opcode == kOpExecutionMode && wordCount >= 6 && words[i + 2] == kExecutionModeLocalSize) {
                return {words[i + 3], words[i + 4], words[i + 5]};
            }
            i += wordCount;
        }
        return {};
    }
}

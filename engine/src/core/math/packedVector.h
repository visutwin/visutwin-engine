// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 14.07.2026
//
// Tightly-packed 4-component POD vectors for GPU uniform/vertex layouts: a plain aggregate,
// byte-identical to `T[4]` (unlike the alignas(16) SIMD Vector4), for structs memcpy'd to the
// device. Aggregate-ness keeps the brace-init arity check.
//
#pragma once

#include <cstdint>
#include <type_traits>

namespace visutwin::canvas
{
    /**
     * @brief Packed 4-component POD vector mirroring a shader `T4` (float4/uint4).
     * @ingroup group_core_math
     */
    template <class T>
    struct PackedVec4
    {
        T x, y, z, w;

        // Relies on four same-type members of a standard-layout aggregate being contiguous.
        constexpr T& operator[](const int i) { return (&x)[i]; }
        constexpr const T& operator[](const int i) const { return (&x)[i]; }
    };

    using PackedVector4f = PackedVec4<float>;
    using PackedVector4u = PackedVec4<uint32_t>;
    using PackedVector4i = PackedVec4<int32_t>;

    static_assert(sizeof(PackedVector4f) == 16 && alignof(PackedVector4f) == 4);
    static_assert(std::is_standard_layout_v<PackedVector4f> && std::is_trivially_copyable_v<PackedVector4f>);
    static_assert(sizeof(PackedVector4u) == 16 && std::is_trivially_copyable_v<PackedVector4u>);
}

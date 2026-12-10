// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 31.08.2025
//
#pragma once

#include <ostream>
#include <numbers>

#if defined(__SSE__) || defined(__SSE2__)
    #include <immintrin.h>
#endif
#if defined(__ARM_NEON)
    #include <arm_neon.h>
#endif
#if defined(__APPLE__)
    #include <simd/simd.h>
#endif

#define USE_SIMD_MATH

// SIMD backend selection priority:
//   1. USE_SIMD_PREFER_NEON forces NEON on ARM (Apple Silicon included), for testing
//   2. SSE on x86
//   3. Apple SIMD on Apple platforms
//   4. NEON on other ARM
//
// The SSE path needs SSE4.1 (_mm_dp_ps, _mm_insert_ps), not just __SSE__, which every x86-64
// target defines; without it x86 falls through to scalar instead of failing to build.
#if defined(USE_SIMD_MATH) && defined(USE_SIMD_PREFER_NEON) && defined(__ARM_NEON)
    #define USE_SIMD_NEON
#elif defined(USE_SIMD_MATH) && defined(__SSE4_1__)
    #define USE_SIMD_SSE
#elif defined(USE_SIMD_MATH) && defined(__APPLE__)
    #define USE_SIMD_APPLE
#elif defined(USE_SIMD_MATH) && defined(__ARM_NEON)
    #define USE_SIMD_NEON
#else
    #undef USE_SIMD_MATH
#endif

namespace visutwin::canvas
{
    // Archimedes' constant (π)
    constexpr float PI = std::numbers::pi;

    // The full circle constant (τ)
    constexpr float TAU = std::numbers::pi * 2;

    constexpr float RAD_TO_DEG = 180.0f / PI;
    constexpr float DEG_TO_RAD = PI / 180.0f;

    constexpr float degToRad(const float degrees) {
        return degrees * DEG_TO_RAD;
    }

    constexpr float radToDeg(const float radians) {
        return radians * RAD_TO_DEG;
    }
}

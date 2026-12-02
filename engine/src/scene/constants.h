// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.09.2025
//
#pragma once

#include <cstdint>
#include <unordered_map>
#include <platform/graphics/constants.h>

namespace visutwin::canvas
{
    // Layer ids, matching the engine's bootstrap layers.
    constexpr int LAYERID_WORLD = 1;

    constexpr int LAYERID_DEPTH = 2;

    constexpr int LAYERID_SKYBOX = 3;

    constexpr int LAYERID_UI = 4;

    constexpr int LAYERID_IMMEDIATE = 5;

    /**
     * How a layer orders the draws of one sublayer: MATERIALMESH minimises state changes (opaque
     * default), BACK2FRONT composites blending correctly (transparent default).
     */
    enum class SortMode
    {
        /// Collection order.
        SORTMODE_NONE = 0,
        /// By MeshInstance::drawOrder.
        SORTMODE_MANUAL = 1,
        /// By material, then mesh.
        SORTMODE_MATERIALMESH = 2,
        /// Farthest first.
        SORTMODE_BACK2FRONT = 3,
        /// Nearest first: early depth test rejects overdraw.
        SORTMODE_FRONT2BACK = 4,
        /// Layer::setCustomSortCallback.
        SORTMODE_CUSTOM = 5
    };

    // Light mask bits.
    constexpr uint32_t MASK_NONE = 0u;
    constexpr uint32_t MASK_AFFECT_DYNAMIC = 1u;
    constexpr uint32_t MASK_AFFECT_LIGHTMAPPED = 2u;
    constexpr uint32_t MASK_BAKE = 4u;

    // Specular occlusion modes.
    constexpr uint32_t SPECOCC_NONE = 0u;
    constexpr uint32_t SPECOCC_AO = 1u;
    constexpr uint32_t SPECOCC_GLOSSDEPENDENT = 2u;

    // Environment projection: infinitely far, or onto a world box (a room).
    enum CubeProjection
    {
        CUBEPROJ_NONE,
        CUBEPROJ_BOX
    };

    // MeshInstance::setRenderStyle: triangles, or each edge once as a line list.
    // DEVIATION: no points style; a mesh draws points through a point-list primitive.
    enum RenderStyle
    {
        RENDERSTYLE_SOLID = 0,
        RENDERSTYLE_WIREFRAME = 1,
    };

    enum SkyType
    {
        SKYTYPE_INFINITE,
        SKYTYPE_BOX,
        SKYTYPE_DOME,
        SKYTYPE_ATMOSPHERE   // Sphere mesh + infinite behavior (camera-following)
    };

    enum class LightType
    {
        LIGHTTYPE_DIRECTIONAL, // Directional (global) light source
        LIGHTTYPE_OMNI,        // Omni-directional (local) light source
        LIGHTTYPE_POINT,       // Point (local) light source
        LIGHTTYPE_SPOT         // Spot (local) light source
    };

    // A non-punctual light is an LTC area light the size of its entity: world X is the width, Z
    // the height; a disk is inscribed in that quad, a sphere takes the longer half axis as
    // radius. It keeps its type's cone, cookie and shadow.
    enum class LightShape
    {
        LIGHTSHAPE_PUNCTUAL = 0,
        LIGHTSHAPE_RECT = 1,
        LIGHTSHAPE_DISK = 2,
        LIGHTSHAPE_SPHERE = 3
    };

    /**
     * Which channel of a scalar map supplies the value; G by default so maps can share one
     * packed texture.
     */
    enum MapChannel
    {
        MAP_CHANNEL_R = 0,
        MAP_CHANNEL_G = 1,
        MAP_CHANNEL_B = 2,
        MAP_CHANNEL_A = 3
    };

    // A light's cookie swizzle ('rgb', 'r', 'g', 'b', 'a'; 'a' means 'aaa').
    enum class CookieChannel
    {
        COOKIE_CHANNEL_RGB = 0,
        COOKIE_CHANNEL_R = 1,
        COOKIE_CHANNEL_G = 2,
        COOKIE_CHANNEL_B = 3,
        COOKIE_CHANNEL_A = 4
    };

    enum class LightFalloff
    {
        LIGHTFALLOFF_LINEAR = 0,
        LIGHTFALLOFF_INVERSESQUARED = 1
    };

    enum class MaskType
    {
        MASK_NONE = static_cast<int>(::visutwin::canvas::MASK_NONE),
        MASK_AFFECT_DYNAMIC = static_cast<int>(::visutwin::canvas::MASK_AFFECT_DYNAMIC),
        MASK_AFFECT_LIGHTMAPPED = static_cast<int>(::visutwin::canvas::MASK_AFFECT_LIGHTMAPPED),
        MASK_BAKE = static_cast<int>(::visutwin::canvas::MASK_BAKE)
    };

    enum class ShadowUpdateType
    {
        SHADOWUPDATE_NONE,      // The shadow map is not to be updated
        SHADOWUPDATE_THISFRAME, // The shadow map is regenerated this frame and not on subsequent frames
        SHADOWUPDATE_REALTIME   // The shadow map is regenerated every frame
    };

    // Tonemapping modes.
    enum Tonemap
    {
        // Camera only: take Scene::toneMapping. Never reaches a shader.
        TONEMAP_INHERIT = -1,
        TONEMAP_LINEAR = 0,
        TONEMAP_FILMIC = 1,
        TONEMAP_HEJL = 2,
        // Narkowicz's per-channel ACES fit.
        TONEMAP_ACES = 3,
        // Hill's ACES 1.x RRT + ODT fit. Not ACES 2.0, despite the name.
        TONEMAP_ACES2 = 4,
        TONEMAP_NEUTRAL = 5,
        TONEMAP_NONE = 6,
        // Blender's AgX (Filament's sigmoid fit).
        TONEMAP_AGX = 7,
        // AgX with more contrast and saturation.
        TONEMAP_AGX_PUNCHY = 8,
    };

    // StandardMaterial::setParallaxMode: OFFSET is one limited tap, OCCLUSION marches the height field.
    enum class ParallaxMode
    {
        PARALLAX_OFFSET = 0,
        PARALLAX_OCCLUSION = 1,
    };

    // Opacity dither patterns; they move per frame while the camera jitters for TAA.
    // DEVIATION: shadow passes dither unjittered.
    enum class DitherMode
    {
        DITHER_NONE = 0,
        DITHER_BAYER2 = 1,
        DITHER_BAYER4 = 2,
        DITHER_BAYER8 = 3,
        DITHER_BAYER16 = 4,
        DITHER_BLUENOISE = 5,   // 32x32 blue-noise tile
        DITHER_IGNNOISE = 6,    // interleaved gradient noise
    };

    // Debug shader passes: the forward output replaced by one surface quantity.
    // DEVIATION: one VT_FEATURE_DEBUG_PASS variant carries every mode as a runtime uniform,
    // where upstream compiles a shader pass per mode.
    enum class DebugShaderPass
    {
        DEBUGPASS_NONE = 0,          // normal forward rendering
        DEBUGPASS_ALBEDO = 1,        // base color, gamma encoded
        DEBUGPASS_WORLDNORMAL = 2,   // world-space normal, remapped to [0, 1]
        DEBUGPASS_OPACITY = 3,
        DEBUGPASS_SPECULARITY = 4,   // F0
        DEBUGPASS_GLOSS = 5,
        DEBUGPASS_METALNESS = 6,
        DEBUGPASS_AO = 7,            // occlusion map only, not SSAO
        DEBUGPASS_EMISSION = 8,      // gamma encoded
        DEBUGPASS_LIGHTING = 9,      // full lighting over a neutral 0.5 albedo
        DEBUGPASS_UV0 = 10,          // uv0 in the red/green channels
    };

    enum class AspectRatioMode
    {
        ASPECT_AUTO,    // Automatically set an aspect ratio to current render target's width divided by height
        ASPECT_MANUAL,  // Use the manual aspect ratio value
    };

    /// How a VSM light's shadow map is blurred (Light::setVsmBlurMode).
    enum BlurMode
    {
        BLUR_BOX = 0,        // every tap weighs the same
        BLUR_GAUSSIAN = 1,   // taps weighted by a gaussian over the blur size
    };

    enum ShadowType
    {
        /** PCF over a 3x3 texel grid. */
        SHADOW_PCF3_32F = 0,

        /**
         * 16-bit exponential variance shadow map; falls back to PCF3 without half-float render
         * targets.
         */
        SHADOW_VSM_16F = 2,

        /**
         * PCF over a 5x5 texel grid (nine bilinear comparisons). DEVIATION: spot and omni lights
         * filter with the 3x3 (one kernel on the local paths).
         */
        SHADOW_PCF5_32F = 4,

        /**
         * One depth comparison. Directional lights only; spot and omni use the 3x3 (DEVIATION).
         */
        SHADOW_PCF1_32F = 5,

        /**
         * Percentage-closer soft shadows (Vogel-disk blocker search). DEVIATION: samples the
         * hardware depth map instead of upstream's R32F linear-depth map.
         */
        SHADOW_PCSS_32F = 6,
    };

    struct ShadowTypeInfo
    {
        const char* name;
        const char* kind;
        PixelFormat format;
        bool pcf = false;
        bool vsm = false;
    };

    extern const std::unordered_map<ShadowType, ShadowTypeInfo> shadowTypeInfo;
}

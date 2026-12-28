// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 14.09.2025
//
#pragma once

#include <cstdint>

namespace visutwin::canvas
{
    enum BufferUsage {
        BUFFER_STATIC = 0,
        BUFFER_DYNAMIC = 1,
        BUFFER_STREAM = 2
    };

    enum class FilterMode : uint32_t {
        FILTER_NEAREST                  = 0, // Point sample filtering
        FILTER_LINEAR                   = 1, // Bilinear filtering
        FILTER_NEAREST_MIPMAP_NEAREST   = 2, // Use the nearest neighbor in the nearest mipmap level
        FILTER_NEAREST_MIPMAP_LINEAR    = 3, // Linearly interpolate in the nearest mipmap level
        FILTER_LINEAR_MIPMAP_NEAREST    = 4, // Use the nearest neighbor after linearly interpolating between mipmap levels
        FILTER_LINEAR_MIPMAP_LINEAR     = 5  // Linearly interpolate both the mipmap levels and between texels
    };

    /// How the mips of content RENDERED into a texture are generated.
    enum class MipmapFilter : uint32_t {
        /// 2x2 average (a blit).
        MIPMAPFILTER_BOX = 0,
        /// About a Gaussian blur (13 bilinear taps), avoiding the blocks and flicker of the box in
        /// blurred small levels. 2D filterable textures only; others use the box.
        MIPMAPFILTER_GAUSSIAN = 1
    };

    enum class TextureProjection : uint32_t {
        TEXTUREPROJECTION_NONE = 0,        // Texture data is not stored in a specific projection format
        TEXTUREPROJECTION_CUBE = 1,        // Cubemap projection (six faces)
        TEXTUREPROJECTION_EQUIRECT = 2,    // Latitude/longitude panorama
        TEXTUREPROJECTION_OCTAHEDRAL = 3   // Octahedral unwrap of the sphere onto a square
    };

    enum class PixelFormat : uint32_t {
        PIXELFORMAT_RGB8 = 6,           // 24-bit RGB (8-bits for a red channel, 8 for green and 8 for blue)
        PIXELFORMAT_RGBA8 = 7,          // 32-bit RGBA (8-bits for a red channel, 8 for green, 8 for blue with 8-bit alpha)
        PIXELFORMAT_DXT1 = 8,           // Block-compressed BC1: 4x4 blocks, 8 bytes/block (RGB + 1-bit alpha)
        PIXELFORMAT_DXT3 = 9,           // Block-compressed BC2: 4x4 blocks, 16 bytes/block (RGBA)
        PIXELFORMAT_DXT5 = 10,          // Block-compressed BC3: 4x4 blocks, 16 bytes/block (RGBA)
        PIXELFORMAT_RGBA16F = 12,       // 16-bit floating point RGBA (16-bit float for each red, green, blue and alpha channel)
        PIXELFORMAT_RGBA32F = 14,       // 32-bit floating point RGBA (32-bit float for each red, green, blue and alpha channel)
        PIXELFORMAT_R32F = 15,          // 32-bit floating point single channel format
        PIXELFORMAT_RG11B10F = 18,      // Packed unsigned float RGB (11/11/10 bits), no alpha
                                        // (reads 1), no negatives.
        PIXELFORMAT_RG32F = 89,         // 32-bit floating point red and green. DEVIATION: upstream's
                                        // value (70) is BGRA8 here
        PIXELFORMAT_R16F = 90,          // 16-bit floating point single channel format
        PIXELFORMAT_R16 = 91,           // 16-bit normalized single channel format (see
                                        // GraphicsDevice::textureNorm16Filterable)
        PIXELFORMAT_DEPTHSTENCIL = 19,  // A readable depth/stencil buffer format
        PIXELFORMAT_DEPTH = 16,         // A readable depth buffer format
        PIXELFORMAT_ASTC_4x4 = 28,      // Block-compressed ASTC 4x4: 16 bytes/block (RGBA) — native on Apple GPUs
        PIXELFORMAT_ASTC_5x5 = 32,      // Block-compressed ASTC 5x5
        PIXELFORMAT_ASTC_6x6 = 35,      // Block-compressed ASTC 6x6
        PIXELFORMAT_ASTC_8x8 = 38,      // Block-compressed ASTC 8x8
        PIXELFORMAT_ASTC_10x10 = 40,    // Block-compressed ASTC 10x10
        PIXELFORMAT_ASTC_12x12 = 41,    // Block-compressed ASTC 12x12
        PIXELFORMAT_R8 = 52,            // 8-bit per-channel (R) format
        PIXELFORMAT_RG8 = 53,           // 8-bit per-channel (RG) format
        PIXELFORMAT_BC4 = 64,           // Block-compressed BC4: one channel
        PIXELFORMAT_BC5 = 65,           // Block-compressed BC5: two channels
        PIXELFORMAT_BC6H = 66,          // Block-compressed BC6H: unsigned HDR RGB
        PIXELFORMAT_BC7 = 67,           // Block-compressed BC7: 4x4 blocks, 16 bytes/block (high-quality RGBA)
        PIXELFORMAT_DEPTH16 = 69,       // A 16-bit depth buffer format
        PIXELFORMAT_BGRA8 = 70,         // The swapchain layout on both backends, for back-buffer
                                        // copy destinations (a blit needs matching formats).

        // Integer formats: read by texel (Load) only, never filtered, blended or resolved; clear
        // values are the raw integers.
        PIXELFORMAT_R8I = 71,           // 8-bit signed integer (R)
        PIXELFORMAT_R8U = 72,           // 8-bit unsigned integer (R)
        PIXELFORMAT_R16I = 73,          // 16-bit signed integer (R)
        PIXELFORMAT_R16U = 74,          // 16-bit unsigned integer (R)
        PIXELFORMAT_R32I = 75,          // 32-bit signed integer (R)
        PIXELFORMAT_R32U = 76,          // 32-bit unsigned integer (R)
        PIXELFORMAT_RG8I = 77,          // 8-bit per-channel signed integer (RG)
        PIXELFORMAT_RG8U = 78,          // 8-bit per-channel unsigned integer (RG)
        PIXELFORMAT_RG16I = 79,         // 16-bit per-channel signed integer (RG)
        PIXELFORMAT_RG16U = 80,         // 16-bit per-channel unsigned integer (RG)
        PIXELFORMAT_RG32I = 81,         // 32-bit per-channel signed integer (RG)
        PIXELFORMAT_RG32U = 82,         // 32-bit per-channel unsigned integer (RG)
        PIXELFORMAT_RGBA8I = 83,        // 8-bit per-channel signed integer (RGBA)
        PIXELFORMAT_RGBA8U = 84,        // 8-bit per-channel unsigned integer (RGBA)
        PIXELFORMAT_RGBA16I = 85,       // 16-bit per-channel signed integer (RGBA)
        PIXELFORMAT_RGBA16U = 86,       // 16-bit per-channel unsigned integer (RGBA)
        PIXELFORMAT_RGBA32I = 87,       // 32-bit per-channel signed integer (RGBA)
        PIXELFORMAT_RGBA32U = 88        // 32-bit per-channel unsigned integer (RGBA)
    };

    // How a multisampled depth is resolved: the first sample, the nearest or the farthest.
    enum class DepthResolveMode
    {
        DEPTHRESOLVE_SAMPLE0 = 0,
        DEPTHRESOLVE_MIN = 1,
        DEPTHRESOLVE_MAX = 2
    };

    enum class TexHint
    {
        TEXHINT_NONE = 0,
        TEXHINT_SHADOWMAP = 1,
        TEXHINT_ASSET = 2,
        TEXHINT_LIGHTMAP = 3
    };

    enum class CullMode {
        CULLFACE_NONE = 0,          // No triangles are culled
        CULLFACE_BACK = 1,          // Triangles facing away from the view direction are culled
        CULLFACE_FRONT = 2,         // Triangles facing the view direction are culled
        CULLFACE_FRONTANDBACK = 3   // Every triangle; points and lines are unaffected
    };

    enum AddressMode
    {
        ADDRESS_REPEAT          = 0, // Ignores the integer part of texture coordinates, using only the fractional part.
        ADDRESS_CLAMP_TO_EDGE   = 1, // Clamps texture coordinate to the range 0 to 1.
        ADDRESS_MIRRORED_REPEAT = 2  // Repeat, mirrored on odd integer parts
    };

    enum TextureProperty
    {
        TEXPROPERTY_MIN_FILTER      = 1,
        TEXPROPERTY_MAG_FILTER      = 2,
        TEXPROPERTY_ADDRESS_U       = 4,
        TEXPROPERTY_ADDRESS_V       = 8,
        TEXPROPERTY_ADDRESS_W       = 16,
        TEXPROPERTY_COMPARE_ON_READ = 32,
        TEXPROPERTY_COMPARE_FUNC    = 64,
        TEXPROPERTY_ANISOTROPY      = 128,
        TEXPROPERTY_ALL             = 255
    };

    bool isCompressedPixelFormat(PixelFormat format);

    /// True for a signed or unsigned integer format (PIXELFORMAT_R8I .. RGBA32U).
    bool isIntegerPixelFormat(PixelFormat format);

    /// True for an unsigned integer format: its clear values are uint32, a signed one's int32.
    bool isUnsignedIntegerPixelFormat(PixelFormat format);

    /// True for a format that stores floating-point values (half, float, BC6H): its colours are
    /// linear as stored, where an 8-bit colour map is authored in sRGB.
    bool isFloatPixelFormat(PixelFormat format);

    uint32_t pixelFormatBytesPerPixel(PixelFormat format);

    /// Bytes per compressed block (0 for uncompressed).
    uint32_t compressedPixelFormatBlockSize(PixelFormat format);

    uint32_t compressedPixelFormatBlockWidth(PixelFormat format);

    uint32_t compressedPixelFormatBlockHeight(PixelFormat format);
}

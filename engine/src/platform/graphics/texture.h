// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.09.2025
//
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <cstddef>
#include <vector>
#include <span>

#include "bindlessResidency.h"
#include "constants.h"
#include "gpu.h"

namespace visutwin::canvas
{
    enum class TextureEncoding
    {
        Default = 0,
        RGBP = 1,
        RGBM = 2,
        // A packed normal map: x in alpha, y in green, z rebuilt (block-compressed normal maps).
        SwizzleGGGR = 3
    };

    class GraphicsDevice;
    struct DeviceVRAM;

    struct TextureOptions
    {
        uint32_t width = 4;
        uint32_t height = 4;
        uint32_t depth = 1;
        PixelFormat format = PixelFormat::PIXELFORMAT_RGBA8;
        FilterMode minFilter = FilterMode::FILTER_LINEAR_MIPMAP_LINEAR;
        FilterMode magFilter = FilterMode::FILTER_LINEAR;
        bool cubemap = false;
        bool volume = false;
        uint32_t arrayLength = 0;
        TextureProjection projection = TextureProjection::TEXTUREPROJECTION_NONE;
        uint32_t numLevels = 0;
        bool mipmaps = true;
        /// See Texture::mipmapFilter.
        MipmapFilter mipmapFilter = MipmapFilter::MIPMAPFILTER_BOX;
        bool storage = false;
        /// More than 1: a MULTISAMPLED 2D texture a render target renders into directly: one
        /// level, no host data, no filtering; it resolves into another texture.
        uint32_t samples = 1;
        /// sRGB-encoded colour: CPU-built mips average in linear light (Texture::srgb).
        bool srgb = false;
        std::string name;
        TexHint profilerHint = TexHint::TEXHINT_NONE;
    };

    /**
     * @brief GPU texture resource supporting 2D, cubemap, volume, and array formats with mipmap management.
     * @ingroup group_platform_graphics
     */
    class Texture : public std::enable_shared_from_this<Texture>
    {
    public:
        explicit Texture(GraphicsDevice* graphicsDevice, const TextureOptions& options = TextureOptions{});

        virtual ~Texture();

        uint32_t width() const { return _width; }

        uint32_t height() const { return _height; }

        uint32_t depth() const { return _depth; }

        bool isArray() const { return _arrayLength > 0; }

        void upload();

        bool needsUpload() const { return _needsUpload; }
        /// Moves each time the content reaches the GPU (process-wide, never 0 after the first
        /// upload), so a consumer copying it elsewhere can tell it changed.
        uint64_t uploadVersion() const { return _uploadVersion; }
        /// The index in the bindless table, within its kind's index space; never 0, except for a
        /// kind with no table array (a cube map: 0, with one error).
        uint32_t bindlessIndex() const;
        BindlessKind bindlessKind() const;
        /// The GPU object was recreated: every device's table rewrites the entry at its next sync.
        /// The backends call it from their recreations.
        void noteGpuObjectChanged();
        bool needsMipmapsUpload() const { return _needsMipmapsUpload; }

        void setNeedsUpload(const bool needsUpload) { _needsUpload = needsUpload; }
        void setNeedsMipmapsUpload(const bool needsMipmapsUpload) { _needsMipmapsUpload = needsMipmapsUpload; }

        bool hasLevels() const { return !_levels.empty(); }
        /// Whether any mip of any face has host data; hasLevels() is true for every texture, so
        /// this is the "created empty" test.
        bool hasHostData() const;
        uint32_t getNumLevels() const { return _numLevels; }
        void* getLevel(uint32_t mipLevel) const;
        // A cubemap's faces and an array texture's layers are stored per face.
        void* getLevel(uint32_t mipLevel, uint32_t face) const;
        size_t getLevelDataSize(uint32_t mipLevel, uint32_t face = 0) const;
        /// Host data for a mip level of a cubemap face (0-5), an array layer, or the texture.
        void setLevelData(uint32_t mipLevel, const uint8_t* data, size_t dataSize, uint32_t face = 0);

        /**
         * Reads a rectangle of one mip level and face or layer back into `out`, tightly packed,
         * BLOCKING. A zero width or height means the whole level. False, leaving `out` alone, for
         * an out-of-range region, a format without byte size or no backend readback. Never read
         * the native handle directly (see gpu::HardwareTexture::read).
         */
        ///
        /// A VOLUME is read by depth slice: `face` is the first, `sliceCount` the count (0: to the
        /// level's last). DEVIATION: upstream reads every slice by default; here one.
        bool read(std::vector<uint8_t>& out, uint32_t x = 0, uint32_t y = 0,
            uint32_t width = 0, uint32_t height = 0, uint32_t mipLevel = 0,
            uint32_t face = 0, uint32_t sliceCount = 1);

        /**
         * The same read WITHOUT blocking: copied into staging at the end of the frame, delivered
         * on this thread at a later frame start once the GPU finished it. A texture destroyed
         * first cancels the read on Vulkan; Metal still delivers. Dropped uncalled with the device.
         */
        bool readAsync(gpu::TextureReadCallback callback, uint32_t x = 0, uint32_t y = 0,
            uint32_t width = 0, uint32_t height = 0, uint32_t mipLevel = 0, uint32_t face = 0,
            uint32_t sliceCount = 1);

        /// A volume's depth halved per level (at least 1); 1 for any other texture.
        uint32_t levelDepth(uint32_t mipLevel) const { return _volume ? std::max(_depth >> mipLevel, 1u) : 1u; }

    private:
        /// Nothing (logged) when the region cannot be read.
        std::optional<gpu::TextureReadRegion> readRegion(const char* what, uint32_t x, uint32_t y,
            uint32_t width, uint32_t height, uint32_t mipLevel, uint32_t face, uint32_t sliceCount) const;

    public:

        /**
         * Copies a block of `source` (same format, uncompressed, another texture) into this one on
         * the GPU; `face` is the face or layer on both sides (a volume's first slice). Metal
         * encodes into the open command buffer, so never inside a render pass; Vulkan submits and
         * waits, so only outside a frame. False, copying nothing, when it cannot.
         */
        struct CopyOptions
        {
            uint32_t sourceMipLevel = 0;
            uint32_t destMipLevel = 0;
            uint32_t face = 0;
            uint32_t sourceX = 0;
            uint32_t sourceY = 0;
            uint32_t width = 0;
            uint32_t height = 0;
            uint32_t destX = 0;
            uint32_t destY = 0;
            uint32_t sliceCount = 1;
        };
        bool copy(const Texture& source, const CopyOptions& options);
        bool copy(const Texture& source) { return copy(source, CopyOptions{}); }

        /**
         * Writes blocks of host data over parts of the GPU texture, all in one submission and
         * without waiting: frames already submitted still read the old texels. The data is copied
         * before this returns. The host levels (setLevelData) are not changed, so a later upload()
         * undoes it. Between frames, on the drawing thread. False, writing nothing, for a block
         * that leaves its level, a compressed or RGB8 format, or a texture last used as a target.
         */
        bool write(std::span<const gpu::TextureWriteRegion> regions);

        bool isCubemap() const { return _cubemap; }

        // How the texel grid maps onto directions (read by reprojectTexture).
        TextureProjection projection() const { return _projection; }
        void setProjection(const TextureProjection projection) { _projection = projection; }

        void* getFaceData(uint32_t mipLevel, uint32_t face) const;
        void* getArrayData(uint32_t mipLevel, uint32_t index) const;

        bool isVolume() const { return _volume; }

        uint32_t getArrayLength() const { return _arrayLength; }
        /// The faces or layers a read, copy or render target can name (a volume's slices:
        /// levelDepth).
        uint32_t layerCount() const { return _cubemap ? 6u : (_arrayLength > 0 ? _arrayLength : 1u); }

        bool mipmaps() const { return _mipmaps; }
        void setMipmaps(bool mipmaps);

        /// The texels are sRGB-encoded colour (the format stays linear): mips built from level 0
        /// average in linear light. An 8-bit 2D texture with only level 0 on the CPU gets its chain
        /// built at upload (textureMips.h); other mipmapped textures generate it on the GPU.
        bool srgb() const { return _srgb; }
        void setSrgb(const bool value)
        {
            if (_srgb != value) {
                _srgb = value;
                _needsUpload = true;
            }
        }

        /// The filter generating mips of RENDERED content: a box blit, or Gaussian, which
        /// GaussianMipmapGenerator renders and the backends leave alone. Applies to the next one.
        MipmapFilter mipmapFilter() const { return _mipmapFilter; }
        void setMipmapFilter(const MipmapFilter filter) { _mipmapFilter = filter; }

        /// A mipmapped 2D texture (no cube, array or volume) asking for the Gaussian filter.
        bool gaussianMipmaps() const
        {
            return _mipmaps && _mipmapFilter == MipmapFilter::MIPMAPFILTER_GAUSSIAN &&
                !_cubemap && !_volume && _arrayLength == 0;
        }

        PixelFormat format() const { return _format; }
        bool storage() const { return _storage; }
        uint32_t samples() const { return _samples; }

        /// Set by RenderTarget when this texture becomes an attachment; a storage hint (Metal:
        /// private, so the GPU can compress it).
        bool renderTargetUse() const { return _renderTargetUse; }
        /// Recreates a GPU object holding no host data with render-target storage (the
        /// constructor creates it before any target says what it is for).
        void setRenderTargetUse(bool value);

        GraphicsDevice* device() const { return _device; }
        gpu::HardwareTexture* impl() const { return _impl.get(); }

        const std::string& name() const { return _name; }
        /// The image file the texture was loaded from (a texture asset), empty for one made in code
        /// or inside a model; a saved scene names the texture by it.
        const std::string& sourceFile() const { return _sourceFile; }
        void setSourceFile(std::string file) { _sourceFile = std::move(file); }
        TextureEncoding encoding() const { return _encoding; }
        void setEncoding(TextureEncoding value) { _encoding = value; }

        void resize(uint32_t width, uint32_t height, uint32_t depth = 1);

        void setMinFilter(FilterMode filter);
        FilterMode minFilter() const { return _minFilter; }

        void setMagFilter(FilterMode filter);
        FilterMode magFilter() const { return _magFilter; }

        void setAddressU(AddressMode address);
        AddressMode addressU() const { return _addressU; }

        void setAddressV(AddressMode address);
        AddressMode addressV() const { return _addressV; }

        void setAddressW(AddressMode address);
        AddressMode addressW() const { return _addressW; }

    protected:
        virtual void propertyChanged(TextureProperty flag);

    private:
        friend class GraphicsDevice;

        void updateNumLevels();
        void clearLevels();

        void recreateImpl(bool enableUpload = true);

        /// Called by the device during teardown: releases the GPU texture and its VRAM share and
        /// forgets the device. CPU data stays; uploads and reads then do nothing.
        void detachFromDevice();

        void trackVram(int64_t size);

        void dirtyAll();

        void adjustVramSizeTracking(DeviceVRAM& vram, int64_t size);

        static uint32_t _nextId;

        std::string _name;
        std::string _sourceFile;
        TextureEncoding _encoding = TextureEncoding::Default;

        GraphicsDevice* _device;
        mutable uint32_t _bindlessIndex = 0;
        mutable bool _bindlessKindWarned = false;

        uint32_t _width;
        uint32_t _height;
        uint32_t _depth;
        uint32_t _arrayLength;

        PixelFormat _format;

        uint32_t _id;

        bool _compressed;
        bool _integerFormat;

        FilterMode _minFilter;
        FilterMode _magFilter;

        bool _cubemap;
        bool _volume;
        bool _mipmaps;
        MipmapFilter _mipmapFilter = MipmapFilter::MIPMAPFILTER_BOX;
        bool _srgb = false;
        // Levels 1.. built on the CPU from level 0, rebuilt at each upload.
        bool _cpuMips = false;
        void buildCpuMips();
        bool _storage = false;
        uint32_t _samples = 1;
        bool _renderTargetUse = false;

        TextureProjection _projection;

        uint32_t _numLevels = 0;
        uint32_t _numLevelsRequested;

        std::vector<std::vector<void*>> _levels;
        std::vector<std::vector<size_t>> _levelDataSizes;
        std::vector<std::vector<std::vector<uint8_t>>> _levelStorage;
        std::vector<std::vector<bool>> _levelsUpdated;

        std::unique_ptr<gpu::HardwareTexture> _impl;

        bool _needsUpload = false;
        uint64_t _uploadVersion = 0;
        bool _needsMipmapsUpload = false;
        bool _mipmapsUploaded = false;

        size_t _gpuSize = 0;

        TexHint _profilerHint;

        AddressMode _addressU = ADDRESS_REPEAT;
        AddressMode _addressV = ADDRESS_REPEAT;
        AddressMode _addressW = ADDRESS_REPEAT;

        uint32_t _renderVersionDirty = 0;
    };
}

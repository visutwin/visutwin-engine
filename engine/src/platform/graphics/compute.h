// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.10.2025
//
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "sceneMapHandles.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Shader;
    class Texture;
    class VertexBuffer;

    /// Fixed slots of the scene maps, outside the name-ordered table, matching vtscenemaps.slang.
    /// Metal: block buffer 30, depth texture 30, colour texture 31 with sampler 15, Hi-Z texture 32.
    /// Vulkan: set 1, bindings 0-4 (depth, colour, sampler, block, pyramid).
    inline constexpr uint32_t kComputeSceneMapsMetalBufferSlot = 30u;
    inline constexpr uint32_t kComputeSceneDepthMetalTextureSlot = 30u;
    inline constexpr uint32_t kComputeSceneColorMetalTextureSlot = 31u;
    inline constexpr uint32_t kComputeSceneColorMetalSamplerSlot = 15u;
    inline constexpr uint32_t kComputeSceneHiZMetalTextureSlot = 32u;
    inline constexpr uint32_t kComputeSceneMapsVulkanSet = 1u;

    /// The block the scene-map module reads (`SceneMapsData`).
    struct ComputeSceneMapsBlock
    {
        float depthCameraParams[4];             // 1 / far, far, near, orthographic
        float depthViewProjectionInverse[16];   // column-major, GL clip (NDC z in [-1, 1])
        uint32_t depthViewport[4];              // x, y of the first texel, width, height
        // x: depth is linear, y: reciprocal linear depth, z: colour is gamma-encoded.
        // DEVIATION: upstream compiles a variant per combination; here the module tests flags.
        uint32_t flags[4];
        // The Hi-Z pyramid's camera parameters and view-projection; hiZInfo x: levels (0: none),
        // y, z: the depth map's size.
        float hiZCameraParams[4];
        float hiZViewProjection[16];
        uint32_t hiZInfo[4];
        uint32_t hiZViewport[4];
    };
    static_assert(sizeof(ComputeSceneMapsBlock) == 224, "ComputeSceneMapsBlock must match SceneMapsData");

    /**
     * A compute shader with its resources, executable on the GPU: storage buffers, textures and
     * loose scalar uniforms.
     *
     * DEVIATION: no shader reflection, so binding indices come from parameter NAMES in sorted
     * order, and they DIFFER per backend (Metal: a namespace per kind; Vulkan: one flat set):
     *
     *   resource                MSL                        GLSL (descriptor set 0)
     *   ----------------------  -------------------------  ------------------------
     *   buffers (b of them)     buffer(0 .. b-1)           binding 0 .. b-1
     *   uniform block           buffer(b), via setBytes    binding b+t
     *   textures (t of them)    texture(0 .. t-1)          binding b .. b+t-1
     *
     * The table is the contract. The uniform block is the scalars packed 4 bytes each in name
     * order (or setUniformBlock's bytes), bound only when non-empty. Metal binds no sampler state:
     * a kernel that filters declares its own sampler.
     */
    class Compute
    {
    public:
        Compute(GraphicsDevice* graphicsDevice, const std::shared_ptr<Shader>& shader, std::string name = "");

        const std::shared_ptr<Shader>& shader() const { return _shader; }
        GraphicsDevice* graphicsDevice() const { return _graphicsDevice; }
        const std::string& name() const { return _name; }

        void setParameter(const std::string& name, Texture* texture);
        /// A storage texture bound as ONE mip level (a write-only view of it), so a kernel can
        /// write several levels of one texture: each level is a parameter of its own. Needs
        /// GraphicsDevice::supportsComputeStorageLevels.
        void setParameter(const std::string& name, Texture* texture, uint32_t mipLevel);
        /// The level a texture parameter is bound at, -1 for the whole texture.
        int textureParameterLevel(const std::string& name) const;
        Texture* getTextureParameter(const std::string& name) const;
        const std::unordered_map<std::string, Texture*>& textureParameters() const { return _textureParameters; }

        /// A storage buffer the kernel reads and/or writes.
        void setParameter(const std::string& name, const std::shared_ptr<VertexBuffer>& buffer);
        const std::map<std::string, std::shared_ptr<VertexBuffer>>& bufferParameters() const
        {
            return _bufferParameters;
        }

        /// Collapsed into one uniform block, in name order (see the class comment).
        void setParameter(const std::string& name, float value);
        void setParameter(const std::string& name, uint32_t value);

        /// Supplies the uniform block verbatim (same slot as the class table), for a struct where
        /// name-ordered scalars would be fragile. Setting a scalar clears it.
        void setUniformBlock(const void* data, size_t size);

        /// Empty when no scalar parameters were set.
        std::vector<uint8_t> uniformData() const;

        /// A grid of workgroups (setupDispatchThreads takes a thread count instead).
        void setupDispatch(uint32_t x, uint32_t y, uint32_t z);
        /// Takes the workgroup counts written at `slot` of the device's indirect dispatch buffer
        /// (or `buffer`), good for the frame the slot was taken in. A direct setup undoes it.
        void setupIndirectDispatch(int slot, std::shared_ptr<VertexBuffer> buffer = nullptr);
        /// -1 for a direct dispatch.
        int indirectSlot() const { return _indirectSlot; }
        /// The given buffer, or the device's.
        std::shared_ptr<VertexBuffer> indirectBuffer() const;
        uint32_t dispatchX() const { return _dispatchX; }
        uint32_t dispatchY() const { return _dispatchY; }
        uint32_t dispatchZ() const { return _dispatchZ; }

        /// A dispatch for a number of THREADS, rounded up to whole workgroups. A one-dimensional
        /// dispatch past maxComputeWorkgroupsPerDimension is spread over rows; the kernel indexes
        /// through the `vtdispatch` module.
        ///
        /// DEVIATION: the caller writes dispatchThreads() into its own uniform block as one uint4,
        /// where upstream assigns uniforms the shader's chunk declares.
        void setupDispatchThreads(uint32_t x, uint32_t y = 1u, uint32_t z = 1u);
        /// (1, 1, 1) after a setupDispatch.
        const std::array<uint32_t, 3>& dispatchThreadCount() const { return _dispatchThreadCount; }
        /// Threads per row: x, or a row of workgroups' threads when spread.
        uint32_t dispatchRowThreads() const { return _dispatchRowThreads; }
        /// The uint4 the `vtdispatch` functions take.
        std::array<uint32_t, 4> dispatchThreads() const
        {
            return {_dispatchThreadCount[0], _dispatchThreadCount[1], _dispatchThreadCount[2], _dispatchRowThreads};
        }

        /// Threads per workgroup: the shader's declared size when it has one, else this (for a
        /// custom MSL kernel). Defaults to 8x8x1; a disagreeing size is ignored with a warning.
        void setThreadgroupSize(uint32_t x, uint32_t y, uint32_t z);
        uint32_t threadgroupSizeX() const { return threadgroupSize()[0]; }
        uint32_t threadgroupSizeY() const { return threadgroupSize()[1]; }
        uint32_t threadgroupSizeZ() const { return threadgroupSize()[2]; }
        std::array<uint32_t, 3> threadgroupSize() const;

        /// Workgroups for `count` in one dimension: {count, 1}, or the fewest rows within
        /// `maxDimension`.
        static std::array<uint32_t, 2> calcDispatchSize(uint32_t count, uint32_t maxDimension);

        /// Attaches a camera's scene depth map for a kernel importing `vtscenemaps`. Read at every
        /// dispatch: the map the camera rendered most recently. Null detaches it.
        void setSceneDepthMap(std::shared_ptr<SceneDepthMapHandle> handle) { _sceneDepthMap = std::move(handle); }

        /// Attaches a camera's scene colour map, linear under a camera frame, gamma otherwise.
        void setSceneColorMap(std::shared_ptr<SceneColorMapHandle> handle) { _sceneColorMap = std::move(handle); }

        /// Attaches a camera's Hi-Z pyramid (requestHiZ). One not built reads as 0 levels over a
        /// substitute that occludes nothing.
        void setHiZMap(std::shared_ptr<HiZMapHandle> handle) { _hiZMap = std::move(handle); }

        const std::shared_ptr<SceneDepthMapHandle>& sceneDepthMap() const { return _sceneDepthMap; }
        const std::shared_ptr<SceneColorMapHandle>& sceneColorMap() const { return _sceneColorMap; }
        const std::shared_ptr<HiZMapHandle>& hiZMap() const { return _hiZMap; }
        bool hasSceneMaps() const { return _sceneDepthMap || _sceneColorMap || _hiZMap; }

        /// The backend calls it as it records the dispatch: resolves the handles, substituting a
        /// 1x1 far depth or pink colour for a missing map (reported once).
        void prepareDispatch();

        /// What prepareDispatch resolved; valid while hasSceneMaps().
        Texture* sceneDepthTexture() const { return _boundSceneDepth.get(); }
        Texture* sceneColorTexture() const { return _boundSceneColor.get(); }
        Texture* sceneHiZTexture() const { return _boundHiZ.get(); }
        const ComputeSceneMapsBlock& sceneMapsBlock() const { return _sceneMapsBlock; }

    private:
        GraphicsDevice* _graphicsDevice = nullptr;
        std::shared_ptr<Shader> _shader = nullptr;
        std::string _name;
        std::unordered_map<std::string, Texture*> _textureParameters;
        std::unordered_map<std::string, uint32_t> _textureParameterLevels;
        // Ordered: the binding index of a buffer / uniform member is its position here.
        std::map<std::string, std::shared_ptr<VertexBuffer>> _bufferParameters;
        std::map<std::string, uint32_t> _uniformParameters;
        // Set by setUniformBlock; takes precedence over _uniformParameters.
        std::vector<uint8_t> _uniformBlock;
        int _indirectSlot = -1;
        std::shared_ptr<VertexBuffer> _indirectBuffer;
        uint32_t _dispatchX = 1u;
        uint32_t _dispatchY = 1u;
        uint32_t _dispatchZ = 1u;
        uint32_t _threadgroupX = 8u;
        uint32_t _threadgroupY = 8u;
        uint32_t _threadgroupZ = 1u;
        std::array<uint32_t, 3> _dispatchThreadCount{1u, 1u, 1u};
        uint32_t _dispatchRowThreads = 1u;
        bool _warnedThreadgroupMismatch = false;
        bool _warnedExtraDimensions = false;

        std::shared_ptr<SceneDepthMapHandle> _sceneDepthMap;
        std::shared_ptr<SceneColorMapHandle> _sceneColorMap;
        // Held for the dispatch: a texture locked from a handle, or a substitute.
        std::shared_ptr<Texture> _boundSceneDepth;
        std::shared_ptr<Texture> _boundSceneColor;
        std::shared_ptr<Texture> _depthSubstitute;
        std::shared_ptr<Texture> _colorSubstitute;
        std::shared_ptr<HiZMapHandle> _hiZMap;
        std::shared_ptr<Texture> _boundHiZ;
        std::shared_ptr<Texture> _hiZSubstitute;
        ComputeSceneMapsBlock _sceneMapsBlock{};
        bool _reportedMissingDepth = false;
        bool _reportedMissingColor = false;
    };
}

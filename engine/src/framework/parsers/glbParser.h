// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.02.2026
//
#pragma once

#include "framework/parsers/animTrackList.h"

#include "scene/gsplat/gsplatData.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "framework/parsers/glbContainerResource.h"
#include "scene/morph.h"

namespace tinygltf { class Model; struct Image; }

namespace visutwin::canvas
{
    class GraphicsDevice;

    // ── Pre-processed model data (background thread → main thread) ──────

    /// What prepareFromModel does on a worker, so createFromPrepared only creates GPU resources.
    struct PreparedGlbData
    {
        /// RGBA8, one per tinygltf::Model::images entry.
        struct ImageData
        {
            std::vector<uint8_t> rgbaPixels;   ///< RGBA8 interleaved pixels.
            int width  = 0;
            int height = 0;
            bool valid = false;                ///< True if conversion succeeded.

            /// KHR_texture_basisu: transcoded to a block format (rgbaPixels stays empty).
            bool isCompressed = false;
            uint32_t compressedFormat = 0;     ///< PixelFormat enum value.
            std::vector<std::vector<uint8_t>> compressedLevels;

            /// A colour map (Texture::srgb); its mip chain is built with the pixels on the decoding thread.
            bool srgb = false;
            std::vector<std::vector<uint8_t>> mipLevels;
        };

        struct PrimitiveData
        {
            std::vector<uint8_t> vertexBytes;  ///< PackedVertex data (88-byte skinned layout when skinned, 72-byte with vertexColors).
            std::vector<uint8_t> indexBytes;    ///< uint32_t index data.
            int vertexCount = 0;
            int drawCount   = 0;
            bool indexed    = false;
            bool skinned    = false;           ///< vertexBytes use the skinned layout (weights+joints).
            /// The 72-byte layout with COLOR_0, drawn with the vertex-colour variant of its material.
            bool vertexColors = false;
            /// The file gave the primitive its TANGENT attribute (none generated).
            bool authoredTangents = false;
            int mode        = 4;               ///< glTF primitive mode.
            Vector3 boundsMin;
            Vector3 boundsMax;
            int materialIndex = -1;
            std::vector<MorphTarget> morphTargets;      ///< CPU morph deltas (GPU buffer built on main thread).
            std::vector<float> morphInitialWeights;     ///< glTF mesh.weights.
            /// POINTS: the 28-byte position + colour layout, drawn unlit.
            bool pointCloud = false;
            /// KHR_materials_variants: (variant index, material index) pairs.
            std::vector<std::pair<int, int>> variantMaterials;
        };

        std::vector<ImageData> images;

        /// meshPrimitives[meshIndex][primIndex].
        std::vector<std::vector<PrimitiveData>> meshPrimitives;

        /// KHR_gaussian_splatting splat sets per mesh; in neither meshPrimitives nor the point merge.
        std::vector<std::vector<std::unique_ptr<GSplatData>>> meshSplats;

        /// Without animations, POINTS primitives merge into one world-space cloud (mergedPoints); with
        /// them, each cloud stays in its node's space so it moves with the node.
        bool pointCloudsMerged = false;
        PrimitiveData mergedPoints;   ///< Valid when pointCloudsMerged and vertexCount > 0.

        /// In the file's order.
        AnimTrackList animTracks;

        size_t dracoPrimitiveCount      = 0;
        size_t dracoDecodeSuccessCount  = 0;
        size_t dracoDecodeFailureCount  = 0;
    };

    // ── GLB parser ──────────────────────────────────────────────────────

    class GlbParser
    {
    public:
        static std::unique_ptr<GlbContainerResource> parse(const std::string& path,
            const std::shared_ptr<GraphicsDevice>& device);

        /// Parse a GLB from memory (e.g. extracted from b3dm).
        static std::unique_ptr<GlbContainerResource> parseFromMemory(
            const std::uint8_t* data, std::size_t length,
            const std::shared_ptr<GraphicsDevice>& device,
            const std::string& debugName = "memory");

        /**
         * Reads a glTF or GLB from memory: the reading step every load path shares. A meshopt FALLBACK
         * buffer is not read (it may hold no data or name a missing file); prepareFromModel decodes its
         * views from the compressed data.
         *
         * @param binary   True for a GLB container, false for glTF JSON text.
         * @param baseDir  Directory relative URIs resolve against (may be empty).
         * @return False with `err` filled when tinygltf refuses the file.
         */
        static bool loadModel(tinygltf::Model& model, const std::uint8_t* data, std::size_t length,
            bool binary, const std::string& baseDir, std::string& err, std::string& warn);

        /// prepareFromModel() then createFromPrepared() on the calling thread; consumes `model`.
        static std::unique_ptr<GlbContainerResource> createFromModel(
            tinygltf::Model& model,
            const std::shared_ptr<GraphicsDevice>& device,
            const std::string& debugName = "memory");

        /**
         * The CPU-heavy half (decode, Draco, vertices, tangents, animation), safe on a worker.
         * `ktx2TargetFormat` must be chosen on the main thread
         * (GraphicsDevice::preferredCompressedRgbaFormat). `debugName` names the file in warnings.
         */
        static PreparedGlbData prepareFromModel(tinygltf::Model& model,
            PixelFormat ktx2TargetFormat, const std::string& debugName = {});

        /// The main-thread half: creates GPU buffers and textures from `prepared` (consumed).
        static std::unique_ptr<GlbContainerResource> createFromPrepared(
            tinygltf::Model& model,
            PreparedGlbData&& prepared,
            const std::shared_ptr<GraphicsDevice>& device,
            const std::string& debugName = "memory");

        /**
         * tinygltf's image loader, registered by loadModel. Decodes NOTHING: images stay encoded
         * (`as_is`) and prepareFromModel decodes them all, one per thread.
         */
        static bool loadImageData(tinygltf::Image* image, int imageIndex,
            std::string* err, std::string* warn, int reqWidth, int reqHeight,
            const unsigned char* bytes, int size, void* userData);
    };
}

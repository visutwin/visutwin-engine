// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
#include "meshLod.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <numbers>

#include <meshoptimizer.h>
#include <spdlog/spdlog.h>

#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/mesh.h"

namespace visutwin::canvas
{
    namespace
    {
        // A float3 attribute of a vertex format: where its first vertex starts and how far apart
        // vertices are, or null when the format has none.
        struct Float3Stream
        {
            const uint8_t* data = nullptr;
            size_t stride = 0;
        };

        Float3Stream float3Stream(const VertexBuffer& buffer, const VertexSemantic semantic)
        {
            const auto& format = buffer.format();
            const auto& storage = buffer.storage();
            if (!format || storage.empty() || buffer.numVertices() <= 0) {
                return {};
            }
            for (const VertexElement& element : format->elements()) {
                if (element.semantic != semantic) {
                    continue;
                }
                if (element.dataType != VertexDataType::TYPE_FLOAT32 || element.componentCount < 3) {
                    return {};
                }
                // An interleaved format strides by the vertex; a planar one keeps each attribute
                // in a stream of its own, starting at the element's offset.
                const size_t stride = format->isInterleaved() ? static_cast<size_t>(format->size())
                    : sizeof(float) * element.componentCount;
                const size_t end = element.offset + stride * static_cast<size_t>(buffer.numVertices() - 1) +
                    sizeof(float) * 3;
                if (end > storage.size()) {
                    return {};
                }
                return {storage.data() + element.offset, stride};
            }
            return {};
        }

        // A float3 stream the simplifier can read in place: 4-byte aligned, at a stride that is
        // a multiple of 4 from 12 to 256 (meshoptimizer asserts it). Any other stream is copied
        // into `packed` as tight float3s, which never reinterprets unaligned bytes as floats.
        const float* simplifierStream(const Float3Stream& stream, const size_t vertexCount, std::vector<float>& packed,
            size_t& stride)
        {
            if (!stream.data) {
                stride = 0;
                return nullptr;
            }
            if (reinterpret_cast<uintptr_t>(stream.data) % alignof(float) == 0 && stream.stride % 4 == 0 &&
                stream.stride >= 12 && stream.stride <= 256) {
                stride = stream.stride;
                return reinterpret_cast<const float*>(stream.data);
            }
            packed.resize(vertexCount * 3);
            for (size_t i = 0; i < vertexCount; ++i) {
                std::memcpy(&packed[i * 3], stream.data + i * stream.stride, sizeof(float) * 3);
            }
            stride = sizeof(float) * 3;
            return packed.data();
        }

        uint32_t readIndex(const std::vector<uint8_t>& storage, const IndexFormat format, const size_t i)
        {
            switch (format) {
            case INDEXFORMAT_UINT8:
                return storage[i];
            case INDEXFORMAT_UINT16: {
                uint16_t value;
                std::memcpy(&value, storage.data() + i * 2, 2);
                return value;
            }
            default: {
                uint32_t value;
                std::memcpy(&value, storage.data() + i * 4, 4);
                return value;
            }
            }
        }
    }

    std::vector<MeshLodIndices> simplifyLodChain(const float* positions, const size_t positionStride,
        const float* normals, const size_t normalStride, const size_t vertexCount, const std::vector<uint32_t>& indices,
        const MeshLodOptions& options)
    {
        std::vector<MeshLodIndices> chain;
        chain.push_back({indices, 0.0f});
        if (!positions || vertexCount == 0 || indices.size() < 3 || indices.size() % 3 != 0) {
            return chain;
        }

        // The simplifier reports its error relative to the mesh's size; this turns it into mesh units.
        const float scale = meshopt_simplifyScale(positions, vertexCount, positionStride);
        unsigned int flags = 0;
        if (options.prune) {
            flags |= meshopt_SimplifyPrune;
        }
        if (options.lockBorder) {
            flags |= meshopt_SimplifyLockBorder;
        }
        const float reduction = std::clamp(options.reduction, 0.05f, 0.95f);
        // At 1 or more a level removing nothing would pass; below 0 none ever would.
        const double minReduction = std::clamp(options.minReduction, 0.0f, 0.99f);
        const float maxError = std::max(options.maxError, 0.0f);
        const float normalWeights[3] = {options.normalWeight, options.normalWeight, options.normalWeight};
        const bool withNormals = normals && options.normalWeight > 0.0f;

        std::vector<uint32_t> scratch(indices.size());
        double target = static_cast<double>(indices.size());
        for (int level = 1; level <= options.maxLevels; ++level) {
            target *= reduction;
            const size_t targetIndices = std::max<size_t>(3, static_cast<size_t>(target / 3.0) * 3);
            float relativeError = 0.0f;
            const size_t count = withNormals
                ? meshopt_simplifyWithAttributes(scratch.data(), indices.data(), indices.size(), positions, vertexCount,
                      positionStride, normals, normalStride, normalWeights, 3, nullptr, targetIndices, maxError, flags,
                      &relativeError)
                : meshopt_simplify(scratch.data(), indices.data(), indices.size(), positions, vertexCount,
                      positionStride, targetIndices, maxError, flags, &relativeError);

            // A level that removes too little is not worth its draw, and the ones after it would
            // stop at the same place: the error bound or the topology holds them.
            const size_t previous = chain.back().indices.size();
            if (count == 0 || static_cast<double>(count) > minReduction * static_cast<double>(previous)) {
                break;
            }
            MeshLodIndices next;
            next.indices.assign(scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(count));
            meshopt_optimizeVertexCache(next.indices.data(), next.indices.data(), count, vertexCount);
            // A level is never reported as closer to the source than the one before it.
            next.error = std::max(relativeError * scale, chain.back().error);
            chain.push_back(std::move(next));
        }
        return chain;
    }

    MeshLodChain generateMeshLods(GraphicsDevice* device, const std::shared_ptr<Mesh>& source,
        const MeshLodOptions& options)
    {
        MeshLodChain chain;
        if (!source) {
            return chain;
        }
        const Primitive primitive = source->getPrimitive(0);
        const auto sourceTriangles = static_cast<int>(primitive.count / 3);
        chain.meshes.push_back(source);
        chain.errors.push_back(0.0f);
        chain.triangleCounts.push_back(sourceTriangles);

        const auto refuse = [&chain](const char* reason) {
            spdlog::warn("generateMeshLods: {}; the mesh keeps its one level", reason);
            return chain;
        };
        const auto vertexBuffer = source->getVertexBuffer();
        if (!device) {
            return refuse("no device");
        }
        if (primitive.type != PRIMITIVE_TRIANGLES || primitive.count < 3 || primitive.count % 3 != 0) {
            return refuse("not a triangle list");
        }
        if (primitive.base < 0) {
            return refuse("its primitive starts before its data");
        }
        if (!vertexBuffer || vertexBuffer->storage().empty()) {
            return refuse("its vertices are not on the CPU");
        }
        const Float3Stream positionStream = float3Stream(*vertexBuffer, VertexSemantic::SEMANTIC_POSITION);
        if (!positionStream.data) {
            return refuse("it has no float3 positions");
        }
        const Float3Stream normalStream = float3Stream(*vertexBuffer, VertexSemantic::SEMANTIC_NORMAL);

        // The source's triangles as absolute vertex indices.
        std::vector<uint32_t> indices(static_cast<size_t>(primitive.count));
        if (primitive.indexed) {
            const auto indexBuffer = source->getIndexBuffer(0);
            if (!indexBuffer || indexBuffer->storage().empty()) {
                return refuse("its indices are not on the CPU");
            }
            const auto& storage = indexBuffer->storage();
            const IndexFormat format = indexBuffer->format();
            // In size_t: base + count can pass INT_MAX.
            if ((static_cast<size_t>(primitive.base) + static_cast<size_t>(primitive.count)) *
                    static_cast<size_t>(indexFormatBytes(format)) > storage.size()) {
                return refuse("its primitive reaches past its index data");
            }
            for (size_t i = 0; i < indices.size(); ++i) {
                // A negative base vertex that takes an index below 0 wraps past every vertex
                // and is refused below.
                const int64_t index = static_cast<int64_t>(readIndex(storage, format,
                    static_cast<size_t>(primitive.base) + i)) + primitive.baseVertex;
                indices[i] = index < 0 ? std::numeric_limits<uint32_t>::max() : static_cast<uint32_t>(index);
            }
        } else {
            for (size_t i = 0; i < indices.size(); ++i) {
                const size_t index = static_cast<size_t>(primitive.base) + i;
                indices[i] = index > std::numeric_limits<uint32_t>::max() ? std::numeric_limits<uint32_t>::max()
                    : static_cast<uint32_t>(index);
            }
        }
        const auto vertexCount = static_cast<size_t>(vertexBuffer->numVertices());
        if (*std::max_element(indices.begin(), indices.end()) >= vertexCount) {
            return refuse("an index reaches past its vertices");
        }

        std::vector<float> packedPositions;
        std::vector<float> packedNormals;
        size_t positionStride = 0;
        size_t normalStride = 0;
        const float* positions = simplifierStream(positionStream, vertexCount, packedPositions, positionStride);
        const float* normals = simplifierStream(normalStream, vertexCount, packedNormals, normalStride);
        const std::vector<MeshLodIndices> levels = simplifyLodChain(positions, positionStride, normals, normalStride,
            vertexCount, indices, options);

        // A level's indices are absolute, so it draws from 0 with no base vertex, in 16 bits
        // where the vertices allow it.
        const bool wide = vertexCount > std::numeric_limits<uint16_t>::max();
        const IndexFormat format = wide ? INDEXFORMAT_UINT32 : INDEXFORMAT_UINT16;
        for (size_t level = 1; level < levels.size(); ++level) {
            const auto& levelIndices = levels[level].indices;
            std::vector<uint8_t> bytes(levelIndices.size() * static_cast<size_t>(indexFormatBytes(format)));
            if (wide) {
                std::memcpy(bytes.data(), levelIndices.data(), bytes.size());
            } else {
                for (size_t i = 0; i < levelIndices.size(); ++i) {
                    const auto value = static_cast<uint16_t>(levelIndices[i]);
                    std::memcpy(bytes.data() + i * 2, &value, 2);
                }
            }
            auto indexBuffer = device->createIndexBuffer(format, static_cast<int>(levelIndices.size()), bytes);
            if (!indexBuffer) {
                spdlog::warn("generateMeshLods: an index buffer could not be created; the chain ends at level {}",
                    level - 1);
                break;
            }
            auto mesh = std::make_shared<Mesh>();
            mesh->setVertexBuffer(vertexBuffer);
            mesh->setIndexBuffer(indexBuffer, 0);
            Primitive levelPrimitive;
            levelPrimitive.type = PRIMITIVE_TRIANGLES;
            levelPrimitive.base = 0;
            levelPrimitive.baseVertex = 0;
            levelPrimitive.count = static_cast<int>(levelIndices.size());
            levelPrimitive.indexed = true;
            mesh->setPrimitive(levelPrimitive, 0);
            // The source's bounds: a visibility range measures to their centre, and every level
            // must measure the same distance for the crossfade's two halves to meet.
            mesh->setAabb(source->aabb());
            chain.meshes.push_back(std::move(mesh));
            chain.errors.push_back(levels[level].error);
            chain.triangleCounts.push_back(static_cast<int>(levelIndices.size() / 3));
        }
        return chain;
    }

    MeshLodChain MeshLodCache::chainFor(GraphicsDevice* device, const std::shared_ptr<Mesh>& source,
        const MeshLodOptions& options)
    {
        if (!source) {
            return {};
        }
        std::vector<Entry>& entries = _chains[source->id()];
        auto found = std::find_if(entries.begin(), entries.end(),
            [&options](const Entry& entry) { return entry.options == options; });
        if (found == entries.end()) {
            MeshLodChain levels = generateMeshLods(device, source, options);
            if (!levels.meshes.empty()) {
                levels.meshes[0] = nullptr;
            }
            entries.push_back({options, std::move(levels)});
            found = std::prev(entries.end());
        }
        MeshLodChain chain = found->levels;
        if (!chain.meshes.empty()) {
            chain.meshes[0] = source;
        }
        return chain;
    }

    size_t MeshLodCache::size() const
    {
        size_t count = 0;
        for (const auto& [id, entries] : _chains) {
            count += entries.size();
        }
        return count;
    }

    std::vector<VisibilityRange> lodVisibilityRanges(const std::vector<float>& errors, const float worldScale,
        const float boundsRadius, const LodDistanceOptions& options)
    {
        std::vector<VisibilityRange> ranges(errors.size());
        if (errors.empty()) {
            return ranges;
        }
        // Pixels per world unit at distance 1.
        // Clamped: at 180 degrees or more the tangent is infinite or negative.
        const float fov = std::clamp(options.verticalFovDegrees, 0.01f, 179.9f);
        const float halfFov = 0.5f * fov * std::numbers::pi_v<float> / 180.0f;
        const float focal = 0.5f * std::max(options.viewportHeight, 1.0f) / std::tan(halfFov);
        const float pixelError = std::max(options.pixelError, 1e-4f);
        const float band = std::max(options.band, 0.0f);
        const float radius = std::max(boundsRadius, 0.0f) * std::max(worldScale, 0.0f);

        // Where each level may take over: its error projects to pixelError pixels there, at the
        // nearest the surface can be. Each switch stays clear of the band before it.
        std::vector<float> switches(errors.size(), 0.0f);
        for (size_t level = 1; level < errors.size(); ++level) {
            const float projected = errors[level] * std::max(options.errorScale, 0.0f) * std::max(worldScale, 0.0f) *
                focal / pixelError + radius;
            const float earliest = switches[level - 1] * (1.0f + band);
            // Never 0: a switch at 0 would give the source a range that hides it everywhere and
            // the last level one that limits nothing, which a second call would simplify again.
            switches[level] = std::max({projected, level == 1 ? projected : earliest,
                std::numeric_limits<float>::min()});
            if (level > 1 && band == 0.0f) {
                switches[level] = std::max(switches[level], std::nextafter(switches[level - 1],
                    std::numeric_limits<float>::infinity()));
            }
        }

        for (size_t level = 0; level < errors.size(); ++level) {
            VisibilityRange& range = ranges[level];
            if (level > 0) {
                range.fadeInStart = switches[level];
                range.fadeInEnd = switches[level] * (1.0f + band);
            }
            if (level + 1 < errors.size()) {
                range.fadeOutStart = switches[level + 1];
                range.fadeOutEnd = switches[level + 1] * (1.0f + band);
            }
        }
        return ranges;
    }
}

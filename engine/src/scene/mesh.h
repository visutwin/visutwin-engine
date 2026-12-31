// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.11.2025
//
#pragma once

#include <cstddef>
#include <cstdint>

#include <core/shape/boundingBox.h>
#include <core/refCountedObject.h>
#include <platform/graphics/indexBuffer.h>
#include <platform/graphics/vertexBuffer.h>
#include <scene/cullVersion.h>

namespace visutwin::canvas
{
    enum PrimitiveType
    {
        PRIMITIVE_POINTS = 0,
        PRIMITIVE_LINES = 1,
        PRIMITIVE_LINELOOP = 2,
        PRIMITIVE_LINESTRIP = 3,
        PRIMITIVE_TRIANGLES = 4,
        PRIMITIVE_TRISTRIP = 5,
        PRIMITIVE_TRIFAN = 6
    };

    /**
     * @brief Describes how vertex and index data should be interpreted for a draw call.
     * @ingroup group_scene_renderer
     */
    struct Primitive
    {
        PrimitiveType type = PrimitiveType::PRIMITIVE_TRIANGLES;

        /** Offset of the first index or vertex */
        int base = 0;

        /** Added to each index before indexing the vertex buffers */
        int baseVertex = 0;

        /** Number of indices or vertices */
        int count = 0;

        /** Per-instance vertex data is fetched from this instance on */
        int firstInstance = 0;

        bool indexed = false;
    };

    /** Vertex/index streams kept while a mesh is modified programmatically. */
    struct GeometryData
    {
        int maxVertices = 0;

        int maxIndices = 0;

        int vertexCount = 0;

        int indexCount = 0;
    };

    /**
     * @brief GPU-resident geometry defined by vertex/index buffers and one or more Primitives.
     * @ingroup group_scene_renderer
     */
    class Mesh : public RefCountedObject
    {
    public:
        /// Creation-order id (stable across runs), which the sort key orders a material's
        /// draws on; never the address.
        uint32_t id() const { return _id; }

        int aabbVer() const { return _aabbVer; }

        const BoundingBox& aabb() const { return _aabb; }

        // Both bump the CullVersion only when what the cull sweep reads changes.
        void setAabb(const BoundingBox& bounds)
        {
            if (!bounds.sameAs(_aabb)) {
                CullVersion::bump();
            }
            _aabb = bounds;
            _aabbVer++;
        }

        void setVertexBuffer(const std::shared_ptr<VertexBuffer>& vb)
        {
            if ((vb == nullptr) != (_vertexBuffer == nullptr)) {
                CullVersion::bump();
            }
            _vertexBuffer = vb;
            _aabbVer++;
        }

        void setIndexBuffer(const std::shared_ptr<IndexBuffer>& ib, const size_t style = 0)
        {
            if (_indexBuffer.size() <= style) {
                _indexBuffer.resize(style + 1);
            }
            _indexBuffer[style] = ib;
            _aabbVer++;
        }

        void setPrimitive(const Primitive& p, const size_t style = 0)
        {
            if (_primitive.size() <= style) {
                _primitive.resize(style + 1);
            }
            _primitive[style] = p;
            _aabbVer++;
        }

        /// Both getters return the mesh's own pointer: valid until the mesh changes, copied to keep
        /// the buffer.
        const std::shared_ptr<VertexBuffer>& getVertexBuffer() const { return _vertexBuffer; }
        [[nodiscard]] bool hasVertexBuffer() const { return _vertexBuffer != nullptr; }

        const std::shared_ptr<IndexBuffer>& getIndexBuffer(const size_t style = 0) const
        {
            static const std::shared_ptr<IndexBuffer> none;
            return style < _indexBuffer.size() ? _indexBuffer[style] : none;
        }

        Primitive getPrimitive(const size_t style = 0) const
        {
            return style < _primitive.size() ? _primitive[style] : Primitive{};
        }

        /// Builds the wireframe style's line list (every triangle edge once) from the solid
        /// geometry; run it again after that changes.
        void generateWireframe();

        /// `style` if that style has geometry, otherwise the solid one.
        size_t drawStyle(const size_t style) const
        {
            return style < _primitive.size() && _primitive[style].count > 0 ? style : 0;
        }

    private:
        void initGeometryData();

        static uint32_t nextId();
        uint32_t _id = nextId();

        int _aabbVer = 0;

        // Object-space bounds
        BoundingBox _aabb;

        std::unique_ptr<GeometryData> _geometryData;

        // Index buffer per render style
        std::vector<std::shared_ptr<IndexBuffer>> _indexBuffer;

        std::shared_ptr<VertexBuffer> _vertexBuffer;

        // Primitive per render style
        std::vector<Primitive> _primitive;
    };
}

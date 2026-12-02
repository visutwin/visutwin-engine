// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.09.2025
//
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace visutwin::canvas
{
    enum class VertexSemantic {
        SEMANTIC_POSITION,
        SEMANTIC_NORMAL,
        SEMANTIC_TANGENT,
        SEMANTIC_BLENDWEIGHT,
        SEMANTIC_BLENDINDICES,
        SEMANTIC_COLOR,
        SEMANTIC_TEXCOORD,
        SEMANTIC_TEXCOORD0,
        SEMANTIC_TEXCOORD1,
        SEMANTIC_TEXCOORD2,
        SEMANTIC_TEXCOORD3,
        SEMANTIC_TEXCOORD4,
        SEMANTIC_TEXCOORD5,
        SEMANTIC_TEXCOORD6,
        SEMANTIC_TEXCOORD7,
        SEMANTIC_ATTR0,
        SEMANTIC_ATTR1,
        SEMANTIC_ATTR2,
        SEMANTIC_ATTR3,
        SEMANTIC_ATTR4,
        SEMANTIC_ATTR5,
        SEMANTIC_ATTR6,
        SEMANTIC_ATTR7,
        SEMANTIC_ATTR8,
        SEMANTIC_ATTR9,
        SEMANTIC_ATTR10,
        SEMANTIC_ATTR11,
        SEMANTIC_ATTR12,
        SEMANTIC_ATTR13,
        SEMANTIC_ATTR14,
        SEMANTIC_ATTR15
    };

    enum class VertexDataType {
        TYPE_INT8 = 0,
        TYPE_UINT8 = 1,
        TYPE_INT16 = 2,
        TYPE_UINT16 = 3,
        TYPE_INT32 = 4,
        TYPE_UINT32 = 5,
        TYPE_FLOAT32 = 6,
        TYPE_FLOAT16 = 7
    };

    struct VertexElement
    {
        VertexSemantic semantic;
        VertexDataType dataType;
        uint8_t componentCount;
        uint32_t offset;
        bool normalized = false;
    };

    /// The layout of vertex data in a VertexBuffer.
    class VertexFormat
    {
    public:
        VertexFormat(int size, bool interleaved = true, bool instancing = false);
        VertexFormat(int size, std::vector<VertexElement> elements,
            bool interleaved = true, bool instancing = false);

        int size() const { return _size; }

        int verticesByteSize() const { return _verticesByteSize; }

        uint32_t renderingHash() const { return _renderingHash; }

        /**
         * Hash of the attribute SET (semantic, type, components, normalization; order, offsets and
         * stride ignored): equal hashes may share a batch. The rendering hash also pins the layout.
         */
        uint32_t batchingHash() const { return _batchingHash; }

        const std::string& renderingHashString() const { return _renderingHashString; }

        bool isInterleaved() const { return _interleaved; }

        bool isInstancing() const { return _instancing; }

        const std::vector<VertexElement>& elements() const { return _elements; }

        static std::vector<VertexElement> standardElements();
        static std::vector<VertexElement> pointElements();
        static std::vector<VertexElement> skinnedElements();
        static std::vector<VertexElement> instanceMatrixElements();

        // Per-instance strides: a column-major float4x4 model matrix, the colour variant followed
        // by a float4 sRGB base colour overriding the material's (VT_FEATURE_INSTANCING_COLOR).
        static constexpr int INSTANCING_MATRIX_SIZE = 64;
        static constexpr int INSTANCING_MATRIX_COLOR_SIZE = 80;

        /** 64 bytes: the model matrix; instances share the material's colour. */
        static std::shared_ptr<VertexFormat> defaultInstancingFormat();

        /** 80 bytes: the model matrix and an sRGB base colour replacing the material's. */
        static std::shared_ptr<VertexFormat> colorInstancingFormat();

        bool hasInstanceColor() const { return _instancing && _size >= INSTANCING_MATRIX_COLOR_SIZE; }

    private:
        int _verticesByteSize = 0;

        int _size;

        uint32_t _renderingHash;

        uint32_t _batchingHash;

        std::string _renderingHashString;

        bool _interleaved;
        bool _instancing;
        std::vector<VertexElement> _elements;
    };
}

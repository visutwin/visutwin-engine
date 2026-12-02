// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 15.09.2026
//
// CPU-side geometry of the built-in render primitives (RenderComponent::setType).
//
// v = 0 is the image's TOP row (AGENTS.md, texture origin): every primitive writes `(u, 1 - v)`;
// tests/primitiveGeometryTests.cpp pins it.
//
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "core/shape/boundingBox.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Mesh;
    class VertexBuffer;

    struct PrimitiveGeometry
    {
        std::vector<float> positions;   // xyz per vertex
        std::vector<float> normals;     // xyz per vertex
        std::vector<float> uvs;         // uv per vertex, v = 0 at the image's top row
        // UV1: the box, cylinder, cone and capsule give each face or part its own padded cell.
        // Empty on the sphere and plane, which use UV0.
        std::vector<float> uvs1;
        // xyzw, derived from the UVs: bitangent cross(n, t) * w points toward -v, the image's top.
        std::vector<float> tangents;
        std::vector<uint32_t> indices;
    };

    PrimitiveGeometry createBoxGeometry();

    struct RoundedBoxGeometryOptions
    {
        float halfExtents[3] = {0.5f, 0.5f, 0.5f};
        /// Clamped to the smallest half extent; 0 gives the plain box.
        float radius = 0.1f;
        /// Across each 90-degree edge; an odd count is rounded up, since faces meet half way round.
        int radiusSegments = 8;
        /// Divisions of the flat part along X, Z and Y.
        int widthSegments = 1;
        int lengthSegments = 1;
        int heightSegments = 1;
        /// 0.5 puts the pivot at the bottom face.
        float yOffset = 0.0f;
    };

    /// Laid out as the box (face order, orientation, UV0 range, UV1 cells), UVs following the
    /// rounded surface. Seam vertices are bit identical on both faces.
    PrimitiveGeometry createRoundedBoxGeometry(const RoundedBoxGeometryOptions& options = {});
    /// Radius 0.5, 48 x 48 bands.
    PrimitiveGeometry createSphereGeometry();
    PrimitiveGeometry createSphereGeometry(float radius, int latitudeBands, int longitudeBands);
    PrimitiveGeometry createCylinderGeometry();
    PrimitiveGeometry createConeGeometry();
    PrimitiveGeometry createCapsuleGeometry();
    PrimitiveGeometry createPlaneGeometry();
    /// The no-argument form: tube 0.2, ring 0.3, 30 segments, 20 sides.
    PrimitiveGeometry createTorusGeometry();
    PrimitiveGeometry createTorusGeometry(float tubeRadius, float ringRadius, float sectorAngleDegrees,
                                          int segments, int sides);
    /// In the XZ plane facing +Y; `ringExponent` above 1 gathers the rings toward the centre.
    /// UVs map the bounding square, v = 0 at -Z.
    PrimitiveGeometry createCircleGeometry(float radius = 0.5f, int sectors = 64, int rings = 8,
                                           float ringExponent = 1.0f);
    /// The cylinder, cone and capsule. A zero radius is a tip; `roundedCaps` makes hemispheres.
    PrimitiveGeometry createConeBaseGeometry(float baseRadius, float peakRadius, float height, int heightSegments,
                                             int capSegments, bool roundedCaps);

    struct GeometryVertexBuffer
    {
        std::shared_ptr<VertexBuffer> vertexBuffer;   // null for empty geometry
        BoundingBox aabb;
    };

    /// The vertex buffer alone, for replacing the vertices of a mesh from createMeshFromGeometry.
    GeometryVertexBuffer createGeometryVertexBuffer(const std::shared_ptr<GraphicsDevice>& device,
                                                    const PrimitiveGeometry& geometry);

    /// Keeps the CPU copies a mesh collider or a bake reads. Null for empty geometry.
    std::shared_ptr<Mesh> createMeshFromGeometry(const std::shared_ptr<GraphicsDevice>& device,
                                                 const PrimitiveGeometry& geometry);
}

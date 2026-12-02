// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// OBJ + MTL file parser for VisuTwin Engine.
//
// Loads Wavefront OBJ geometry and companion MTL materials using tinyobjloader,
// producing a GlbContainerResource that plugs into the existing asset pipeline
// (same instantiateRenderEntity() path as the GLB parser).
//
// Custom OBJ loader.
// This is a VisuTwin-specific addition for robot visualization.
//
#pragma once

#include <memory>
#include <string>

#include "framework/parsers/glbContainerResource.h"

namespace visutwin::canvas
{
    class GraphicsDevice;

    struct ObjParserConfig
    {
        /// E.g. 0.001 for mm -> m.
        float uniformScale = 1.0f;

        /// Z-up CAD to Y-up: (x, y, z) -> (x, z, -y).
        bool flipYZ = false;

        bool flipWinding = false;

        /// Smooth normals when the file has none.
        bool generateNormals = true;

        bool generateTangents = true;

        /// Empty: the .obj's directory.
        std::string mtlSearchPath;
    };

    class ObjParser
    {
    public:
        /// The OBJ and its MTL; nullptr on failure.
        static std::unique_ptr<GlbContainerResource> parse(
            const std::string& path,
            const std::shared_ptr<GraphicsDevice>& device,
            const ObjParserConfig& config = ObjParserConfig{});
    };
}

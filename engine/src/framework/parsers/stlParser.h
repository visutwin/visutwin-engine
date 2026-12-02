// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// STL (Stereolithography) file parser for VisuTwin Engine.
//
// Loads binary and ASCII STL geometry, producing a GlbContainerResource that
// plugs into the existing asset pipeline (same instantiateRenderEntity() path
// as the GLB and OBJ parsers).
//
// STL files have no materials, no UVs, no hierarchy, and only face normals.
// The parser provides optional crease-angle smooth normal generation and
// configurable default PBR material properties.
//
// Custom STL loader.
// This is a VisuTwin-specific addition for robot/CAD visualization.
//
#pragma once

#include <memory>
#include <string>

#include "framework/parsers/glbContainerResource.h"

namespace visutwin::canvas
{
    class GraphicsDevice;

    struct StlParserConfig
    {
        /// E.g. 0.001 for mm -> m.
        float uniformScale = 1.0f;

        /// Z-up CAD to Y-up: (x, y, z) -> (x, z, -y).
        bool flipYZ = false;

        bool flipWinding = false;

        /// Smooth normals by crease angle; false gives flat face normals.
        bool generateSmoothNormals = false;

        /// Degrees: adjacent faces closer than this are smoothed, the rest stay hard edges.
        float creaseAngle = 40.0f;

        /// From the normals (STL has no UVs).
        bool generateTangents = true;

        /// STL carries no material: the default's colour, metalness and roughness.
        float diffuseR = 0.8f;
        float diffuseG = 0.8f;
        float diffuseB = 0.8f;

        float metalness = 0.0f;

        float roughness = 0.5f;
    };

    class StlParser
    {
    public:
        /// Binary or ASCII; nullptr on failure.
        static std::unique_ptr<GlbContainerResource> parse(
            const std::string& path,
            const std::shared_ptr<GraphicsDevice>& device,
            const StlParserConfig& config = StlParserConfig{});
    };
}

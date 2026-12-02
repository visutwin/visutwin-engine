// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Assimp-based multi-format 3D model parser for VisuTwin Engine.
//
// Loads Collada (.dae), FBX (.fbx), 3DS, PLY, and other Assimp-supported
// formats, producing a GlbContainerResource that plugs into the existing
// asset pipeline (same instantiateRenderEntity() path as the GLB parser).
//
// Collada files with Phong/Lambert materials are automatically converted
// to PBR via shininess-to-roughness and specular-to-metalness heuristics.
//
// Custom Assimp loader.
// This is a VisuTwin-specific addition for robot/CAD visualization.
//
#pragma once

#include <memory>
#include <string>

#include "framework/parsers/glbContainerResource.h"

namespace visutwin::canvas
{
    class GraphicsDevice;

    struct AssimpParserConfig
    {
        /// E.g. 0.01 for cm -> m.
        float uniformScale = 1.0f;

        /// Z-up CAD to Y-up: (x, y, z) -> (x, z, -y).
        bool flipYZ = false;

        bool flipWinding = false;

        /// Degrees, for aiProcess_GenSmoothNormals.
        float smoothingAngle = 80.0f;

        /// aiProcess_CalcTangentSpace, with a Lengyel fallback.
        bool generateTangents = true;

        bool optimizeMeshes = true;
    };

    class AssimpParser
    {
    public:
        /// DAE, FBX, 3DS, PLY and the rest; nullptr on failure.
        static std::unique_ptr<GlbContainerResource> parse(
            const std::string& path,
            const std::shared_ptr<GraphicsDevice>& device,
            const AssimpParserConfig& config = AssimpParserConfig{});
    };
}

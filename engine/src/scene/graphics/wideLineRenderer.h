// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2026
//
// Draws a collection of WideLines.
#pragma once

#include <memory>
#include <vector>

#include "core/math/matrix4.h"
#include "scene/graphics/wideLine.h"
#include "scene/graphics/wideLineSegmentBuffer.h"

namespace visutwin::canvas
{
    class Engine;
    class Entity;
    class GraphicsDevice;
    class Mesh;
    class ShaderMaterial;
    class VertexBuffer;

    /// Whether a line's width is a count of screen pixels or a world-space size.
    enum class LineWidthUnits { Pixels, World };

    /**
     * Renders every WideLine it owns in one instanced draw, one instance per SEGMENT expanded in the
     * vertex shader, so lines of any style share the batch. Nothing is uploaded until update().
     */
    class WideLineRenderer
    {
    public:
        WideLineRenderer(Engine* engine, std::shared_ptr<GraphicsDevice> device);
        ~WideLineRenderer();

        void add(WideLine* line);
        void remove(WideLine* line);
        [[nodiscard]] const std::vector<WideLine*>& lines() const { return _lines; }

        /// Owned by the engine root; disabling it hides the lines and keeps their data.
        [[nodiscard]] Entity* entity() const { return _entity; }

        LineWidthUnits widthUnits() const { return _widthUnits; }
        void setWidthUnits(const LineWidthUnits value) { _widthUnits = value; _dirty = true; }

        /// The layers the batch draws on (default: World).
        void setLayers(const std::vector<int>& layers);

        /// Alpha-blend the lines by each line's opacity (default off: opaque).
        void setBlend(bool enabled);

        /// Test (and write) depth (default on).
        void setDepthTest(bool enabled);

        /// The render target size in pixels, needed to expand a screen-space width.
        void setScreenSize(float width, float height);

        /// Rebuilds the instance data of every line that changed; cheap when none did.
        void update();

    private:
        void rebuild();

        Engine* _engine = nullptr;
        std::shared_ptr<GraphicsDevice> _device;
        std::vector<WideLine*> _lines;

        Entity* _entity = nullptr;
        std::shared_ptr<Mesh> _mesh;
        std::shared_ptr<ShaderMaterial> _material;
        // One segment buffer per frame in flight (wideLineSegmentBuffer.h).
        wideline::SegmentBufferRing _segmentBuffers;

        struct LineParams { float screenSize[4] = {1.0f, 1.0f, 1.0f, 1.0f}; };
        LineParams _params;

        std::vector<int> _layers;
        LineWidthUnits _widthUnits = LineWidthUnits::Pixels;
        bool _dirty = true;
    };
}

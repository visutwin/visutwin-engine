// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.10.2026
//
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "framework/input/uiGeometryArena.h"
#include "scene/materials/shaderMaterial.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class GraphNode;
    class Layer;
    class Mesh;
    class MeshInstance;
    class Texture;

    /// Render2d's material: its shader, its three textures and its uniform block.
    class Render2dMaterial final : public ShaderMaterial
    {
    public:
        /// The same numbers on both backends; combined image samplers on Vulkan.
        static constexpr int kRegularPage0Slot = 0;
        static constexpr int kBoldPage0Slot = 1;
        static constexpr int kGraphSlot = 3;
        static constexpr int kRegularPage1Slot = 4;
        static constexpr int kBoldPage1Slot = 5;

        /// The textures, each may be null while unused.
        struct Textures
        {
            Texture* regularPage0 = nullptr;
            Texture* boldPage0 = nullptr;
            Texture* regularPage1 = nullptr;
            Texture* boldPage1 = nullptr;
            Texture* graph = nullptr;

            bool operator==(const Textures&) const = default;
        };

        explicit Render2dMaterial(const std::shared_ptr<GraphicsDevice>& device);

        void setTextures(const Textures& textures);
        /// Moves the uniforms version only when a value changed.
        void setUniforms(const std::array<float, 4>& clr, const std::array<float, 4>& params,
                         const std::array<float, 4>& pages);

        [[nodiscard]] const std::array<float, 4>& clr() const { return _data.clr; }
        [[nodiscard]] const std::array<float, 4>& params() const { return _data.params; }
        [[nodiscard]] const std::array<float, 4>& pages() const { return _data.pages; }

        void getTextureSlots(std::vector<TextureSlot>& slots) const override;
        const void* customUniformData(size_t& outSize) const override;

    private:
        struct alignas(16) Data
        {
            std::array<float, 4> clr = {1.0f, 1.0f, 1.0f, 1.0f};
            std::array<float, 4> params = {0.0f, 4.0f, 1.0f, 1.0f};
            std::array<float, 4> pages = {1.0f, 1.0f, 0.0f, 0.0f};
        } _data;
        Textures _textures;
    };

    /**
     * Screen-space quads (rectangles, MSDF glyphs, graph rows) drawn as ONE mesh instance, once
     * per frame by the first camera rendering its layer. Positions in points from the bottom
     * left, texture coordinates in texels from the top left, colours 0xAABBGGRR written as is.
     *
     * The list is rebuilt (startFrame(), then quads) only when it changes. DEVIATION: a graph
     * scrolls by a uniform cursor rather than by rewriting its quads each frame, since a vertex
     * rewritten in place on Metal lands in memory frames in flight still read.
     */
    class Render2d
    {
    public:
        enum class Mode : uint8_t
        {
            Solid = 0,
            Text = 1,           // regular, font page 0
            Graph = 2,
            TextBold = 3,       // bold, font page 0
            TextPage1 = 4,      // regular, font page 1
            TextBoldPage1 = 5   // bold, font page 1
        };

        /// The text mode drawing `page` (0 or 1) of the regular or bold font.
        static Mode textMode(bool bold, int page)
        {
            if (page == 1) {
                return bold ? Mode::TextBoldPage1 : Mode::TextPage1;
            }
            return bold ? Mode::TextBold : Mode::Text;
        }

        /// The most quads a list may hold; a quad past it is dropped with one warning.
        static constexpr int kMaxQuads = 8192;

        explicit Render2d(const std::shared_ptr<GraphicsDevice>& device);
        ~Render2d();

        Render2d(const Render2d&) = delete;
        Render2d& operator=(const Render2d&) = delete;

        /// The target's size in points, which quad positions are measured in.
        void setTargetSize(float width, float height);
        [[nodiscard]] float targetWidth() const { return _targetWidth; }
        [[nodiscard]] float targetHeight() const { return _targetHeight; }

        /// Quads are cut to this rectangle (points, bottom-left origin) as they are added.
        void setClip(float x, float y, float width, float height);
        void clearClip();

        /// Begins a new quad list; the previous one stays drawn until the next render().
        void startFrame();

        /**
         * Returns the quad's index, or -1 when clipped away or the list is full. (u, v, uw, uh)
         * is the source rectangle in texels, v from the top row.
         */
        int quad(float x, float y, float width, float height, float u, float v, float uw, float uh,
                 float textureWidth, float textureHeight, Mode mode, uint32_t color);

        int rect(float x, float y, float width, float height, uint32_t color);

        /**
         * A graph quad over row `row` of a history texture of the given size, ending at the
         * cursor: its newest column is drawn at the right edge, one texel per point.
         */
        int graph(float x, float y, float width, float height, int row,
                  float textureWidth, float textureHeight, uint32_t color);

        [[nodiscard]] int quadCount() const { return static_cast<int>(_quads.size()); }

        /// The font pages and the graph history.
        void setTextures(const Render2dMaterial::Textures& textures);
        /// The MSDF pixel range, and the size of each font page (shared by both styles).
        void setMsdf(float pixelRange, float page0Width, float page0Height, float page1Width, float page1Height);
        /// Where the history texture's write cursor is, in texels.
        void setGraphCursor(float texels, float textureWidth);
        /// Multiplies every fragment.
        void setColor(float r, float g, float b, float a);

        /// Puts the overlay on `layer` (null takes it off) and commits a changed list. Once a frame.
        void render(Layer* layer);
        void setLayer(Layer* layer);

        [[nodiscard]] MeshInstance* meshInstance() const { return _meshInstance.get(); }
        [[nodiscard]] Render2dMaterial* material() const { return _material.get(); }
        /// The packed vertices of the current list, for inspection.
        [[nodiscard]] const std::vector<float>& vertices() const { return _vertices; }

    private:
        void commit();

        struct Quad
        {
            float x0, y0, x1, y1;   // points, clipped
            float u0, v0, u1, v1;   // normalised; v0 at the bottom edge
            float bottom, top;      // height fractions of the clipped edges
            float invHeight;
            Mode mode;
            uint32_t color;
        };

        std::shared_ptr<GraphicsDevice> _device;
        std::shared_ptr<UiGeometryArena> _arena;
        std::unique_ptr<UiGeometryArena::Block> _block;
        std::shared_ptr<Mesh> _mesh;
        std::shared_ptr<Render2dMaterial> _material;
        std::unique_ptr<GraphNode> _node;
        std::unique_ptr<MeshInstance> _meshInstance;
        Layer* _layer = nullptr;

        std::vector<Quad> _quads;
        std::vector<float> _vertices;
        std::vector<uint32_t> _indices;
        bool _dirty = true;
        bool _warnedFull = false;

        std::array<float, 4> _clr = {1.0f, 1.0f, 1.0f, 1.0f};
        // (graph cursor u, MSDF pixel range, MSDF atlas width, MSDF atlas height)
        std::array<float, 4> _params = {0.0f, 4.0f, 1.0f, 1.0f};
        // (page 1 width, page 1 height, 0, 0)
        std::array<float, 4> _pages = {1.0f, 1.0f, 0.0f, 0.0f};

        float _targetWidth = 1.0f;
        float _targetHeight = 1.0f;
        float _clipLeft = 0.0f;
        float _clipBottom = 0.0f;
        float _clipRight = 0.0f;
        float _clipTop = 0.0f;
        bool _clipped = false;
    };
}

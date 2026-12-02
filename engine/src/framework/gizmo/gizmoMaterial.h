// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
// The unlit material every gizmo shape and mesh line draws with: a flat gamma colour, clip z
// clamped so the near and far planes never cut a shape, and optionally a constant fragment depth
// (planes behind the other shapes at 1, angle guides in front at 0).
//
#pragma once

#include <memory>

#include "core/math/color.h"
#include "scene/materials/material.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Texture;

    class GizmoMaterial final : public Material
    {
    public:
        explicit GizmoMaterial(const std::shared_ptr<GraphicsDevice>& device);

        const Color& color() const { return _color; }
        void setColor(const Color& color);

        /// -1 keeps the interpolated depth; 0..1 writes that depth for every fragment.
        float depth() const { return _depth; }
        void setDepth(float depth);

        /// Both on by default.
        void setDepthTest(bool value);
        void setDepthWrite(bool value);
        bool depthTest() const { return _depthTest; }
        bool depthWrite() const { return _depthWrite; }

        /// Polygon offset, constant and slope alike; positive is away from the camera.
        void setDepthBias(float value);
        float depthBias() const { return _depthBias; }

        /// Its alpha scales the colour's (an icon glyph).
        void setCoverageTexture(Texture* texture);

        const void* customUniformData(size_t& outSize) const override;

    private:
        void updateDepthState();
        void updateShader();

        struct alignas(16) Block
        {
            float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
            float depth[4] = {-1.0f, 0.0f, 0.0f, 0.0f};
        };

        std::shared_ptr<GraphicsDevice> _device;
        Color _color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        float _depth = -1.0f;
        bool _depthTest = true;
        bool _depthWrite = true;
        float _depthBias = 0.0f;
        bool _textured = false;
        Block _block;
        mutable Block _drawn;
    };
}

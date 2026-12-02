// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.09.2026
//
// A texture divided into named frames. Rects are in texture pixels with y from the BOTTOM of
// the image; the border is the 9-slice inset (left, bottom, right, top); the pivot is 0..1.
//
// DEVIATION: the texture is borrowed (upstream destroys it), and change listeners are a
// version counter the image element compares.
//
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include "core/math/vector2.h"
#include "core/math/vector4.h"

namespace visutwin::canvas
{
    class Texture;

    struct TextureAtlasFrame
    {
        /// x, y (from the bottom), width, height, in texture pixels.
        Vector4 rect = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
        Vector2 pivot = Vector2(0.5f, 0.5f);
        Vector4 border = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
    };

    class TextureAtlas
    {
    public:
        Texture* texture() const { return _texture; }
        void setTexture(Texture* value)
        {
            _texture = value;
            ++_version;
        }

        const std::unordered_map<std::string, TextureAtlasFrame>& frames() const { return _frames; }
        void setFrames(std::unordered_map<std::string, TextureAtlasFrame> value)
        {
            _frames = std::move(value);
            ++_version;
        }

        void setFrame(const std::string& key, const TextureAtlasFrame& frame)
        {
            _frames[key] = frame;
            ++_version;
        }

        void removeFrame(const std::string& key)
        {
            if (_frames.erase(key) > 0) {
                ++_version;
            }
        }

        /// The frame named `key`, or null.
        const TextureAtlasFrame* frame(const std::string& key) const
        {
            const auto it = _frames.find(key);
            return it != _frames.end() ? &it->second : nullptr;
        }

        /// Bumped by every change.
        uint64_t version() const { return _version; }

    private:
        Texture* _texture = nullptr;
        std::unordered_map<std::string, TextureAtlasFrame> _frames;
        uint64_t _version = 1;
    };
}

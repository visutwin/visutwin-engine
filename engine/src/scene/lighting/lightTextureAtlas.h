// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <memory>
#include <vector>

#include "core/math/vector4.h"
#include "platform/graphics/graphicsDevice.h"

namespace visutwin::canvas
{
    class Light;
    class Texture;
    class RenderTarget;
    class ShadowMap;

    /**
     * One 2D depth atlas holding every clustered local shadow map, split into square slots, one per
     * shadow-casting spot or omni light (an omni's six faces in a 3x2 grid of tiles).
     *
     * A light keeps its slot while the slot's size still matches, so a one-shot shadow survives; a
     * light handed a different slot is flagged `atlasSlotUpdated` and re-armed. Rects are
     * normalized (x, y, width, height) with a top-left origin.
     */
    class LightTextureAtlas
    {
    public:
        /// Pixels a cube face is rendered past its 90 degrees, so a filter at the tile edge stays
        /// inside it. The shader insets its face UV by the same amount.
        static constexpr int kShadowEdgePixels = 3;

        /// A slot's border kept clear of a spot's viewport (sized for a 5-tap filter).
        static constexpr int kSpotEdgePixels = 4;

        explicit LightTextureAtlas(const std::shared_ptr<GraphicsDevice>& device) : _device(device) {}

        /// The atlas resolution and the split (empty: one equal square per light). Both may
        /// change at any time; a new resolution resizes in place and re-slots every light.
        /// `importanceSizing` sizes slots by view coverage while no split is given.
        void configure(int resolution, const std::vector<int>& atlasSplit, bool importanceSizing = false);

        /// The RGBA8 cookie atlas, laid out with the shadow atlas's slot rects at its own
        /// resolution. Created by the first update holding a cookie light; a changed resolution
        /// bumps cookieAtlasVersion so every cookie is copied again.
        void configureCookies(int resolution, bool anyCookieLight);
        Texture* cookieAtlasTexture() const { return _cookieTexture.get(); }
        const std::shared_ptr<RenderTarget>& cookieRenderTarget() const { return _cookieRenderTarget; }
        int cookieAtlasVersion() const { return _cookieVersion; }

        /// Assigns slots to this frame's shadow-casting local lights and writes their viewports
        /// and shadow-map wrapper. Lights left over get no shadow this frame.
        void update(const std::vector<Light*>& lights);

        Texture* shadowAtlasTexture() const { return _texture.get(); }
        const std::shared_ptr<RenderTarget>& renderTarget() const { return _renderTarget; }
        int resolution() const { return _resolution; }

        /// Bumped whenever the contents are lost or the slots re-laid-out; a light recording
        /// another version no longer owns its slot.
        int version() const { return _version; }

        // ── Pure layout helpers, held by tests/lightTextureAtlasTests.cpp ──────────

        /// The slot rects for a split: `split[0]` squares on a side, each subdivided again by
        /// `split[1 + i * n + j]` when > 1. Sorted largest first (the assignment order).
        static std::vector<Vector4> subdivide(const std::vector<int>& split);

        /// Importance sizing: a slot LEVEL is how many times the atlas side is halved.

        /// The highest level: 64-pixel slots, never more than 64 along a side.
        static int importanceMaxLevel(int resolution);

        /// The level a light covering `screenSize` of the view asks for (one less for an omni).
        /// `previous` (-1: none) is kept until the coverage is three quarters of a level away.
        static int importanceWantedLevel(float screenSize, bool omni, int previous, int maxLevel);

        /// A light's wanted level and the level of the slot it holds (-1: none).
        struct ImportanceRequest
        {
            int wantedLevel = 0;
            int heldLevel = -1;
        };

        /// The level each light gets, -1 for none: all halved while they exceed the atlas, then
        /// the smallest requests dropped until the rest fit, then the free area handed back to
        /// the largest requests, holders of a larger slot first.
        static std::vector<int> importanceLevels(const std::vector<ImportanceRequest>& requests, int maxLevel);

        /// Places squares of the given levels (-1: none), largest first, each aligned to its
        /// side. A light keeps `kept[i]` when its size matches and nothing placed earlier covers
        /// it (`keptOut[i]`). Returns false, placing nothing, when the levels exceed the atlas.
        static bool placeLevels(const std::vector<int>& levels, const std::vector<Vector4>& kept,
            std::vector<Vector4>& rects, std::vector<bool>& keptOut);

        /// The equal-square split for `lightCount` lights.
        static std::vector<int> automaticSplit(int lightCount);

        /// The rect of an omni face (+X, -X, +Y, -Y, +Z, -Z) within `slot`: a 3x2 tile grid.
        static Vector4 omniFaceRect(const Vector4& slot, int face);

        /// `slot` inset by `edgePixels` on every side.
        static Vector4 spotViewport(const Vector4& slot, int resolution, int edgePixels);

        /// The face and face UV of a light-to-fragment direction, the shader's
        /// `getCubemapFaceCoordinates` mirrored for tests.
        static Vector2 cubemapFaceCoordinates(const Vector3& dir, int& faceIndex);

    private:
        struct Slot
        {
            Vector4 rect;
            float size = 0.0f;
            const Light* light = nullptr;
            bool used = false;
        };

        void ensureCreated();
        void updateImportance(const std::vector<Light*>& lights);
        void assignSlot(Light* light, int slotIndex, bool reassigned);
        void writeViewports(Light* light) const;

        std::shared_ptr<GraphicsDevice> _device;
        std::shared_ptr<Texture> _texture;
        std::shared_ptr<RenderTarget> _renderTarget;
        std::shared_ptr<ShadowMap> _shadowMap;

        int _resolution = 2048;
        int _pendingResolution = 2048;
        std::vector<int> _pendingSplit;
        bool _importanceSizing = false;
        bool _importanceLayout = false;   // the slots in use were laid out by importance
        std::vector<int> _split;
        std::vector<Slot> _slots;
        int _version = 0;

        std::shared_ptr<Texture> _cookieTexture;
        std::shared_ptr<RenderTarget> _cookieRenderTarget;
        int _cookieVersion = 0;
    };
}

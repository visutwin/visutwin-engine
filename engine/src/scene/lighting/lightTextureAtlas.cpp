// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//

#include "lightTextureAtlas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include <spdlog/spdlog.h>

#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "scene/light.h"
#include "scene/renderer/shadowMap.h"
#include "platform/graphics/texture.h"
#include "platform/graphics/renderTarget.h"

namespace visutwin::canvas
{
    namespace
    {
        // Where each cube face's tile sits in a slot's 3x3 grid: faces +X, -X, +Y, -Y, +Z, -Z in the order
        // LightCamera::pointLightRotations renders them. Column = axis, row = sign.
        constexpr int kCubeTileOffsets[6][2] = {
            {0, 0}, {0, 1}, {1, 0}, {1, 1}, {2, 0}, {2, 1}
        };
    }

    std::vector<int> LightTextureAtlas::automaticSplit(const int lightCount)
    {
        const int gridSize = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(std::max(lightCount, 1)))));
        return {gridSize};
    }

    std::vector<Vector4> LightTextureAtlas::subdivide(const std::vector<int>& split)
    {
        std::vector<Vector4> rects;
        const int splitCount = split.empty() ? 1 : std::max(split[0], 1);
        if (splitCount <= 1) {
            rects.emplace_back(0.0f, 0.0f, 1.0f, 1.0f);
            return rects;
        }
        const float invSize = 1.0f / static_cast<float>(splitCount);
        for (int i = 0; i < splitCount; ++i) {
            for (int j = 0; j < splitCount; ++j) {
                const Vector4 rect = Vector4(static_cast<float>(i), static_cast<float>(j), 1.0f, 1.0f) * invSize;
                const size_t nextIndex = 1 + static_cast<size_t>(i * splitCount + j);
                const int nextSplit = nextIndex < split.size() ? split[nextIndex] : 1;
                if (nextSplit > 1) {
                    const float invNext = invSize / static_cast<float>(nextSplit);
                    const Vector4 origin(rect.getX(), rect.getY(), 0.0f, 0.0f);
                    for (int x = 0; x < nextSplit; ++x) {
                        for (int y = 0; y < nextSplit; ++y) {
                            rects.push_back(origin +
                                Vector4(static_cast<float>(x), static_cast<float>(y), 1.0f, 1.0f) * invNext);
                        }
                    }
                } else {
                    rects.push_back(rect);
                }
            }
        }
        // Largest first: the lights are ranked by screen size and take slots in order.
        std::stable_sort(rects.begin(), rects.end(),
            [](const Vector4& a, const Vector4& b) { return a.getZ() > b.getZ(); });
        return rects;
    }

    Vector4 LightTextureAtlas::omniFaceRect(const Vector4& slot, const int face)
    {
        const int clamped = std::clamp(face, 0, 5);
        const float tile = slot.getZ() / 3.0f;
        const Vector4 origin(slot.getX(), slot.getY(), 0.0f, 0.0f);
        return origin + Vector4(static_cast<float>(kCubeTileOffsets[clamped][0]),
            static_cast<float>(kCubeTileOffsets[clamped][1]), 1.0f, 1.0f) * tile;
    }

    Vector4 LightTextureAtlas::spotViewport(const Vector4& slot, const int resolution, const int edgePixels)
    {
        const float inset = static_cast<float>(edgePixels) / static_cast<float>(std::max(resolution, 1));
        // Offset the corner by the inset and shrink the size by twice it, the size never
        // below zero. The corner is not clamped: max against -infinity returns it as is.
        constexpr float kNoClamp = -std::numeric_limits<float>::infinity();
        return Vector4::max(slot + Vector4(inset, inset, -2.0f * inset, -2.0f * inset),
            Vector4(kNoClamp, kNoClamp, 0.0f, 0.0f));
    }

    Vector2 LightTextureAtlas::cubemapFaceCoordinates(const Vector3& dir, int& faceIndex)
    {
        // Cubemap face coordinates with the V term NEGATED: this engine's targets are
        // top-down rather than bottom-up GL storage, so v runs the other way.
        // tests/lightTextureAtlasTests.cpp holds this against the cameras' real
        // projection.
        const Vector3 absDir = dir.abs();
        const float ax = absDir.getX();
        const float ay = absDir.getY();
        const float az = absDir.getZ();
        float ma;
        Vector2 uv;
        if (az >= ax && az >= ay) {
            faceIndex = dir.getZ() < 0.0f ? 5 : 4;
            ma = 0.5f / az;
            uv = Vector2(dir.getZ() < 0.0f ? -dir.getX() : dir.getX(), dir.getY());
        } else if (ay >= ax) {
            faceIndex = dir.getY() < 0.0f ? 3 : 2;
            ma = 0.5f / ay;
            uv = Vector2(dir.getX(), dir.getY() < 0.0f ? dir.getZ() : -dir.getZ());
        } else {
            faceIndex = dir.getX() < 0.0f ? 1 : 0;
            ma = 0.5f / ax;
            uv = Vector2(dir.getX() < 0.0f ? dir.getZ() : -dir.getZ(), dir.getY());
        }
        return uv * ma + Vector2(0.5f);
    }

    void LightTextureAtlas::configure(const int resolution, const std::vector<int>& atlasSplit,
        const bool importanceSizing)
    {
        _pendingResolution = std::max(1, resolution);
        _pendingSplit = atlasSplit;
        _importanceSizing = importanceSizing;
    }

    int LightTextureAtlas::importanceMaxLevel(const int resolution)
    {
        int level = 0;
        while (level < 6 && (resolution >> (level + 1)) >= 64) {
            ++level;
        }
        return level;
    }

    int LightTextureAtlas::importanceWantedLevel(const float screenSize, const bool omni, const int previous,
        const int maxLevel)
    {
        // Halvings of the view's height the light's bounds cover, less one for an omni light.
        const float exact = -std::log2(std::clamp(screenSize, 1e-4f, 1.0f)) - (omni ? 1.0f : 0.0f);
        const int nearest = std::clamp(static_cast<int>(std::lround(exact)), 0, maxLevel);
        if (previous < 0 || previous > maxLevel) {
            return nearest;
        }
        return std::fabs(exact - static_cast<float>(previous)) > 0.75f ? nearest : previous;
    }

    std::vector<int> LightTextureAtlas::importanceLevels(const std::vector<ImportanceRequest>& requests,
        const int maxLevel)
    {
        const size_t count = requests.size();
        std::vector<int> levels(count, -1);
        if (count == 0) {
            return levels;
        }
        // Areas in units of the smallest slot, so the sums are exact.
        const auto area = [maxLevel](const int level) {
            return level < 0 ? int64_t{0} : int64_t{1} << (2 * (maxLevel - level));
        };
        const int64_t atlasArea = area(0);
        const auto total = [&] {
            int64_t sum = 0;
            for (const int level : levels) {
                sum += area(level);
            }
            return sum;
        };

        for (size_t i = 0; i < count; ++i) {
            levels[i] = std::clamp(requests[i].wantedLevel, 0, maxLevel);
        }
        // Too much asked for: everyone gives up a level at a time.
        while (total() > atlasArea) {
            bool changed = false;
            for (int& level : levels) {
                if (level < maxLevel) {
                    ++level;
                    changed = true;
                }
            }
            if (!changed) {
                break;
            }
        }

        // The order the atlas serves in: asking for most first, then holding the larger
        // slot (so equal lights do not trade places), then as given.
        std::vector<size_t> order(count);
        for (size_t i = 0; i < count; ++i) {
            order[i] = i;
        }
        const auto held = [&](const size_t i) {
            return requests[i].heldLevel < 0 ? maxLevel + 1 : requests[i].heldLevel;
        };
        std::stable_sort(order.begin(), order.end(), [&](const size_t a, const size_t b) {
            if (requests[a].wantedLevel != requests[b].wantedLevel) {
                return requests[a].wantedLevel < requests[b].wantedLevel;
            }
            return held(a) < held(b);
        });

        // More lights than the smallest slots: the last served go without.
        for (size_t i = count; i-- > 0 && total() > atlasArea;) {
            levels[order[i]] = -1;
        }

        // What is left over goes back, never past what was asked for.
        for (bool changed = true; changed;) {
            changed = false;
            for (const size_t i : order) {
                const int level = levels[i];
                if (level <= 0 || level <= std::clamp(requests[i].wantedLevel, 0, maxLevel)) {
                    continue;
                }
                if (total() - area(level) + area(level - 1) <= atlasArea) {
                    levels[i] = level - 1;
                    changed = true;
                }
            }
        }
        return levels;
    }

    bool LightTextureAtlas::placeLevels(const std::vector<int>& levels, const std::vector<Vector4>& kept,
        std::vector<Vector4>& rects, std::vector<bool>& keptOut)
    {
        const size_t count = levels.size();
        rects.assign(count, Vector4(0.0f, 0.0f, 0.0f, 0.0f));
        keptOut.assign(count, false);
        int deepest = 0;
        for (const int level : levels) {
            deepest = std::max(deepest, level);
        }
        const int cells = 1 << deepest;   // the atlas as a grid of the smallest slot placed
        int64_t area = 0;
        for (const int level : levels) {
            if (level >= 0) {
                const int side = cells >> level;
                area += static_cast<int64_t>(side) * side;
            }
        }
        if (area > static_cast<int64_t>(cells) * cells) {
            return false;
        }

        std::vector<uint8_t> used(static_cast<size_t>(cells) * cells, 0);
        const auto blockFree = [&](const int x, const int y, const int side) {
            for (int j = y; j < y + side; ++j) {
                for (int i = x; i < x + side; ++i) {
                    if (used[static_cast<size_t>(j) * cells + i]) {
                        return false;
                    }
                }
            }
            return true;
        };
        const auto take = [&](const size_t index, const int x, const int y, const int side) {
            for (int j = y; j < y + side; ++j) {
                for (int i = x; i < x + side; ++i) {
                    used[static_cast<size_t>(j) * cells + i] = 1;
                }
            }
            const float scale = 1.0f / static_cast<float>(cells);
            rects[index] = Vector4(static_cast<float>(x), static_cast<float>(y), static_cast<float>(side),
                static_cast<float>(side)) * scale;
        };

        // The slots held already, where they are still the right size and where they were.
        std::vector<size_t> order;
        order.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            if (levels[i] < 0) {
                continue;
            }
            order.push_back(i);
            if (i >= kept.size() || kept[i].getZ() <= 0.0f) {
                continue;
            }
            const int side = cells >> levels[i];
            const float x = kept[i].getX() * static_cast<float>(cells);
            const float y = kept[i].getY() * static_cast<float>(cells);
            const int cellX = static_cast<int>(std::lround(x));
            const int cellY = static_cast<int>(std::lround(y));
            const bool aligned = std::fabs(x - static_cast<float>(cellX)) < 1e-3f &&
                std::fabs(y - static_cast<float>(cellY)) < 1e-3f && cellX % side == 0 && cellY % side == 0 &&
                cellX + side <= cells && cellY + side <= cells;
            const bool sameSize = std::fabs(kept[i].getZ() * static_cast<float>(cells) - static_cast<float>(side)) < 1e-3f;
            if (aligned && sameSize && blockFree(cellX, cellY, side)) {
                take(i, cellX, cellY, side);
                keptOut[i] = true;
            }
        }

        // The rest, largest first: every slot placed so far is at least as large and sits
        // at a multiple of its side, so the atlas is a grid of this slot's size whose cells
        // are whole or free, unless a kept slot of a smaller size broke one up.
        std::stable_sort(order.begin(), order.end(),
            [&](const size_t a, const size_t b) { return levels[a] < levels[b]; });
        for (const size_t i : order) {
            if (keptOut[i]) {
                continue;
            }
            const int side = cells >> levels[i];
            bool placed = false;
            for (int y = 0; y < cells && !placed; y += side) {
                for (int x = 0; x < cells && !placed; x += side) {
                    if (blockFree(x, y, side)) {
                        take(i, x, y, side);
                        placed = true;
                    }
                }
            }
            if (!placed) {
                // The kept slots are in the way: lay everything out afresh, which fits.
                if (std::any_of(keptOut.begin(), keptOut.end(), [](const bool value) { return value; })) {
                    return placeLevels(levels, {}, rects, keptOut);
                }
                return false;
            }
        }
        return true;
    }

    void LightTextureAtlas::ensureCreated()
    {
        if (_texture) {
            if (_pendingResolution != _resolution) {
                // A live resolution change: the same
                // Texture and RenderTarget objects are RESIZED rather than replaced, so
                // the ShadowMap wrapper every light holds, and the raw pointer the
                // device binds each frame, stay valid; the backends retire the old GPU
                // image themselves (Vulkan defers the destroy behind the frame fences,
                // Metal's command buffers retain what they reference). The contents are
                // lost, so the version bumps and every light is re-slotted and re-armed
                // in update().
                spdlog::info("LightTextureAtlas: resolution {} -> {}", _resolution, _pendingResolution);
                _resolution = _pendingResolution;
                _renderTarget->resize(_resolution, _resolution);
                ++_version;
            }
            return;
        }
        _resolution = _pendingResolution;

        TextureOptions options;
        options.name = "ClusterShadowAtlas";
        options.profilerHint = TexHint::TEXHINT_SHADOWMAP;
        options.width = static_cast<uint32_t>(_resolution);
        options.height = static_cast<uint32_t>(_resolution);
        options.format = PixelFormat::PIXELFORMAT_DEPTH;
        options.mipmaps = false;
        // PCF compares per tap; the shader filters, not the sampler.
        options.minFilter = FilterMode::FILTER_NEAREST;
        options.magFilter = FilterMode::FILTER_NEAREST;
        _texture = std::make_shared<Texture>(_device.get(), options);
        _texture->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        _texture->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);

        RenderTargetOptions rt;
        rt.graphicsDevice = _device.get();
        rt.name = "ClusterShadowAtlasRT";
        rt.depthBuffer = _texture.get();
        rt.depth = true;
        _renderTarget = _device->createRenderTarget(rt);

        _shadowMap = ShadowMap::createAtlas(_texture, _renderTarget);
        ++_version;
    }

    void LightTextureAtlas::configureCookies(const int resolution, const bool anyCookieLight)
    {
        if (!anyCookieLight && !_cookieTexture) {
            return;
        }
        const int size = std::max(resolution, 4);
        if (_cookieTexture) {
            if (static_cast<int>(_cookieTexture->width()) != size) {
                _cookieRenderTarget->resize(size, size);
                ++_cookieVersion;
            }
            return;
        }

        TextureOptions options;
        options.name = "ClusterCookieAtlas";
        options.width = static_cast<uint32_t>(size);
        options.height = static_cast<uint32_t>(size);
        options.format = PixelFormat::PIXELFORMAT_RGBA8;
        options.mipmaps = false;
        options.minFilter = FilterMode::FILTER_LINEAR;
        options.magFilter = FilterMode::FILTER_LINEAR;
        _cookieTexture = std::make_shared<Texture>(_device.get(), options);
        _cookieTexture->setAddressU(AddressMode::ADDRESS_CLAMP_TO_EDGE);
        _cookieTexture->setAddressV(AddressMode::ADDRESS_CLAMP_TO_EDGE);

        RenderTargetOptions rt;
        rt.graphicsDevice = _device.get();
        rt.name = "ClusterCookieAtlasRT";
        rt.colorBuffer = _cookieTexture.get();
        rt.depth = false;
        _cookieRenderTarget = _device->createRenderTarget(rt);
        ++_cookieVersion;
    }

    void LightTextureAtlas::assignSlot(Light* light, const int slotIndex, const bool reassigned)
    {
        Slot& slot = _slots[static_cast<size_t>(slotIndex)];
        slot.light = light;
        slot.used = true;
        light->setAtlasViewportAllocated(true);
        light->setAtlasViewport(slot.rect);
        if (reassigned) {
            light->setAtlasSlotUpdated(true);
            light->setAtlasVersion(_version);
            light->setAtlasSlotIndex(slotIndex);
            // A one-shot shadow that has already rendered lives in the OLD slot;
            // the new one is blank until it renders once more.
            if (light->shadowUpdateMode() == ShadowUpdateType::SHADOWUPDATE_NONE) {
                light->setShadowUpdateMode(ShadowUpdateType::SHADOWUPDATE_THISFRAME);
            }
        }
    }

    void LightTextureAtlas::writeViewports(Light* light) const
    {
        const Vector4& slot = light->atlasViewport();
        const bool isOmni = light->type() == LightType::LIGHTTYPE_OMNI;
        const int faceCount = light->numShadowFaces();
        for (int face = 0; face < faceCount; ++face) {
            LightRenderData* rd = light->getRenderData(nullptr, face);
            if (!rd) {
                continue;
            }
            const Vector4 rect = isOmni
                ? omniFaceRect(slot, face)
                : spotViewport(slot, _resolution, kSpotEdgePixels);
            rd->shadowViewport = rect;
            rd->shadowScissor = rect;
        }
    }

    void LightTextureAtlas::update(const std::vector<Light*>& lights)
    {
        ensureCreated();

        // Every light in the list starts unallocated; only an assignment below says
        // otherwise. A light that was in the atlas last frame and is not in the list
        // now (culled, disabled, shadows off) is not touched here: the renderer clears
        // its allocation when it resets light visibility for the frame.
        for (auto* light : lights) {
            if (light) {
                light->setAtlasViewportAllocated(false);
                light->setAtlasSlotUpdated(false);
                light->setAtlasSlotNeedsClear(false);
            }
        }

        std::vector<Light*> ranked;
        ranked.reserve(lights.size());
        for (auto* light : lights) {
            if (light) {
                ranked.push_back(light);
            }
        }
        if (ranked.empty()) {
            return;
        }

        if (_importanceSizing && _pendingSplit.empty()) {
            updateImportance(ranked);
            return;
        }
        if (_importanceLayout) {
            // Back to a split: nothing of the importance layout is a slot of it.
            _importanceLayout = false;
            _split.clear();
        }

        // Re-split when the count (or the authored split) changes. Slots are laid out
        // largest first, and a light whose slot is reused keeps its contents.
        const std::vector<int> split = _pendingSplit.empty()
            ? automaticSplit(static_cast<int>(ranked.size())) : _pendingSplit;
        if (split != _split) {
            _split = split;
            ++_version;
            const auto rects = subdivide(_split);
            _slots.clear();
            _slots.reserve(rects.size());
            for (const auto& rect : rects) {
                _slots.push_back(Slot{rect, rect.getZ(), nullptr, false});
            }
        }
        for (auto& slot : _slots) {
            slot.used = false;
        }

        // The lights covering most of the picture take the biggest slots. Stable, so
        // an exact tie keeps the caller's order and the layout does not churn.
        std::stable_sort(ranked.begin(), ranked.end(),
            [](const Light* a, const Light* b) { return a->maxScreenSize() > b->maxScreenSize(); });

        const size_t assignCount = std::min(ranked.size(), _slots.size());
        if (assignCount < ranked.size()) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                spdlog::warn("LightTextureAtlas: {} lights need a slot but the split holds {} — "
                    "the rest cast no shadow", ranked.size(), _slots.size());
            }
        }

        // First pass: a light whose previous slot is still its own and the same size
        // as the one it would get now keeps it — no re-render for a static light.
        for (size_t i = 0; i < assignCount; ++i) {
            Light* light = ranked[i];
            light->setShadowMap(_shadowMap);
            const int previous = light->atlasSlotIndex();
            if (light->atlasVersion() == _version && previous >= 0 &&
                previous < static_cast<int>(_slots.size())) {
                const Slot& slot = _slots[static_cast<size_t>(previous)];
                if (slot.light == light && !slot.used && slot.size == _slots[i].size) {
                    assignSlot(light, previous, false);
                }
            }
        }

        // Second pass: everyone else takes the next free slot in size order.
        size_t nextSlot = 0;
        for (size_t i = 0; i < assignCount; ++i) {
            Light* light = ranked[i];
            if (light->atlasViewportAllocated()) {
                continue;
            }
            while (nextSlot < _slots.size() && _slots[nextSlot].used) {
                ++nextSlot;
            }
            if (nextSlot >= _slots.size()) {
                break;
            }
            assignSlot(light, static_cast<int>(nextSlot), true);
        }

        for (size_t i = 0; i < assignCount; ++i) {
            if (ranked[i]->atlasViewportAllocated()) {
                writeViewports(ranked[i]);
            }
        }
    }

    void LightTextureAtlas::updateImportance(const std::vector<Light*>& lights)
    {
        if (!_importanceLayout) {
            // From a split: no light holds a slot of this layout yet.
            _importanceLayout = true;
            _slots.clear();
            _split.clear();
            ++_version;
        }

        const int maxLevel = importanceMaxLevel(_resolution);
        const size_t count = lights.size();
        std::vector<ImportanceRequest> requests(count);
        std::vector<Vector4> kept(count, Vector4(0.0f, 0.0f, 0.0f, 0.0f));
        for (size_t i = 0; i < count; ++i) {
            Light* light = lights[i];
            light->setShadowMap(_shadowMap);
            const bool omni = light->type() == LightType::LIGHTTYPE_OMNI;
            const int wanted = importanceWantedLevel(light->maxScreenSize(), omni, light->atlasWantedLevel(), maxLevel);
            light->setAtlasWantedLevel(wanted);
            requests[i].wantedLevel = wanted;
            // The slot the light holds, while the layout it was given in still stands.
            const int previous = light->atlasSlotIndex();
            if (light->atlasVersion() == _version && previous >= 0 && previous < static_cast<int>(_slots.size()) &&
                _slots[static_cast<size_t>(previous)].light == light) {
                kept[i] = _slots[static_cast<size_t>(previous)].rect;
                requests[i].heldLevel = static_cast<int>(std::lround(-std::log2(std::max(kept[i].getZ(), 1e-6f))));
            }
        }

        const std::vector<int> levels = importanceLevels(requests, maxLevel);
        std::vector<Vector4> rects;
        std::vector<bool> keptOut;
        if (!placeLevels(levels, kept, rects, keptOut)) {
            return;   // cannot happen: importanceLevels never hands out more than the atlas
        }

        size_t unserved = 0;
        std::vector<Slot> slots;
        slots.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            Light* light = lights[i];
            if (levels[i] < 0) {
                ++unserved;
                continue;
            }
            const int index = static_cast<int>(slots.size());
            slots.push_back(Slot{rects[i], rects[i].getZ(), light, true});
            light->setAtlasViewportAllocated(true);
            light->setAtlasViewport(rects[i]);
            light->setAtlasSlotIndex(index);
            light->setAtlasVersion(_version);
            if (!keptOut[i]) {
                light->setAtlasSlotUpdated(true);
                light->setAtlasSlotNeedsClear(true);
                // A one-shot shadow that has already rendered lives in the old slot.
                if (light->shadowUpdateMode() == ShadowUpdateType::SHADOWUPDATE_NONE) {
                    light->setShadowUpdateMode(ShadowUpdateType::SHADOWUPDATE_THISFRAME);
                }
            }
            writeViewports(light);
        }
        _slots = std::move(slots);

        if (unserved > 0) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                spdlog::warn("LightTextureAtlas: {} lights need a slot and the atlas holds {} of its smallest — "
                    "the rest cast no shadow", count, count - unserved);
            }
        }
    }
}

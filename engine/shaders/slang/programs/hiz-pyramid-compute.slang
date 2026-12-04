// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// The whole Hi-Z pyramid in one dispatch (HiZPyramidGenerator): the same exact reduction as
// `hiz-pyramid` (a texel covers the 2x2 at twice its coordinate, the last one widened over an odd
// source's last column or row), read from the scene depth slot (vtscenemaps) and written into
// one view per level (level00 .. level13, levels past the pyramid's bound to its last).
//
// A workgroup takes a tile of 32 depth texels a side (16 at level 0, 1 at level 4); the last
// tile of a row or column takes the remainder too, so every last texel's wider source stays in
// one workgroup. There are as many tiles as level 4 has texels. Level 0 is a texel a thread,
// levels 1 to 4 go through groupshared memory. Each workgroup then leaves its level-4 texel in
// `tiles` and counts itself in `counter`; the last one to finish reduces the levels past 4 from
// those and sets the counter back to 0.
import vtscenemaps;

struct HiZComputeParams
{
    int4 depth;   // xy: the depth's size, z: the pyramid's levels
    int4 tiles;   // xy: tiles across and down (level 4's size), z: their number
};

// Compute's table: buffers, then the level views, then the block. Metal numbers the views apart
// from the buffers (texture 0-13), whatever the u register says.
// Atomics only: their values are seen across workgroups within the dispatch.
[[vk::binding(0, 0)]] RWStructuredBuffer<Atomic<uint>> counter : register(u0);
[[vk::binding(1, 0)]] RWStructuredBuffer<Atomic<uint>> tiles : register(u1);
[[vk::binding(2, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level00 : register(u2);
[[vk::binding(3, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level01 : register(u3);
[[vk::binding(4, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level02 : register(u4);
[[vk::binding(5, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level03 : register(u5);
[[vk::binding(6, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level04 : register(u6);
[[vk::binding(7, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level05 : register(u7);
[[vk::binding(8, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level06 : register(u8);
[[vk::binding(9, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level07 : register(u9);
[[vk::binding(10, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level08 : register(u10);
[[vk::binding(11, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level09 : register(u11);
[[vk::binding(12, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level10 : register(u12);
[[vk::binding(13, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level11 : register(u13);
[[vk::binding(14, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level12 : register(u14);
[[vk::binding(15, 0)]] [vk::image_format("rg32f")] WTexture2D<float2> level13 : register(u15);
[[vk::binding(16, 0)]] ConstantBuffer<HiZComputeParams> params : register(b2);

static const int kThreads = 16;
// The last level a tile reduces alone: a tile is 32 depth texels a side, 16 at level 0.
static const int kTileLevel = 4;
// A level held in groupshared memory is at most this many texels a side.
static const int kShared = 32;
groupshared float2 hizShared[2][kShared * kShared];
groupshared uint hizLast;

int2 levelSize(int level)
{
    return max(params.depth.xy >> (level + 1), int2(1, 1));
}

// The texels of the level below that texel t of a level of size `size` covers, inclusive.
void childRange(int2 t, int2 size, int2 childSize, out int2 first, out int2 last)
{
    first = t * 2;
    last = min(first + int2(1, 1), childSize - int2(1, 1));
    if (t.x == size.x - 1) {
        last.x = childSize.x - 1;
    }
    if (t.y == size.y - 1) {
        last.y = childSize.y - 1;
    }
}

float2 combine(float2 a, float2 b)
{
    return float2(min(a.x, b.x), max(a.y, b.y));
}

void writeLevel(int level, int2 texel, float2 value)
{
    if (level >= params.depth.z) {
        return;
    }
    const uint2 at = uint2(texel);
    switch (level) {
    case 0: level00.Store(at, value); break;
    case 1: level01.Store(at, value); break;
    case 2: level02.Store(at, value); break;
    case 3: level03.Store(at, value); break;
    case 4: level04.Store(at, value); break;
    case 5: level05.Store(at, value); break;
    case 6: level06.Store(at, value); break;
    case 7: level07.Store(at, value); break;
    case 8: level08.Store(at, value); break;
    case 9: level09.Store(at, value); break;
    case 10: level10.Store(at, value); break;
    case 11: level11.Store(at, value); break;
    case 12: level12.Store(at, value); break;
    default: level13.Store(at, value); break;
    }
}

// Texel t of level 0, from the depth, written.
float2 levelZero(int2 t)
{
    int2 first, last;
    childRange(t, levelSize(0), params.depth.xy, first, last);
    float2 range = float2(1.0, 0.0);
    for (int y = first.y; y <= last.y; y++) {
        for (int x = first.x; x <= last.x; x++) {
            const float depth = computeSceneDepthMap.Load(int3(x, y, 0)).r;
            range = combine(range, float2(depth, depth));
        }
    }
    writeLevel(0, t, range);
    return range;
}

// A level-4 texel (one tile) as the last workgroup reads it.
float2 tileValue(int2 t)
{
    const uint index = uint(t.y * params.tiles.x + t.x) * 2u;
    return float2(asfloat(tiles[index].load()), asfloat(tiles[index + 1u].load()));
}

[shader("compute")]
[numthreads(16, 16, 1)]
void hiZPyramidMain(uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID)
{
    const int2 tile = int2(groupId.xy);
    const int2 lastTile = params.tiles.xy - int2(1, 1);
    const int2 local = int2(threadId.xy);
    const bool firstThread = threadId.x == 0u && threadId.y == 0u;

    // Level 0 of the tile, a texel a thread (the last tile's remainder looping).
    int2 origin = tile * 16;
    const int2 end = select(tile == lastTile, levelSize(0), origin + int2(16, 16));
    for (int y = origin.y + local.y; y < end.y; y += kThreads) {
        for (int x = origin.x + local.x; x < end.x; x += kThreads) {
            hizShared[0][(y - origin.y) * kShared + (x - origin.x)] = levelZero(int2(x, y));
        }
    }
    GroupMemoryBarrierWithGroupSync();

    // Levels 1 to 4 of the tile, from groupshared memory.
    int source = 0;
    for (int level = 1; level <= kTileLevel; level++) {
        const int span = 16 >> level;
        const int2 levelOrigin = tile * span;
        const int2 levelEnd = select(tile == lastTile, levelSize(level), levelOrigin + int2(span, span));
        for (int y = levelOrigin.y + local.y; y < levelEnd.y; y += kThreads) {
            for (int x = levelOrigin.x + local.x; x < levelEnd.x; x += kThreads) {
                int2 first, last;
                childRange(int2(x, y), levelSize(level), levelSize(level - 1), first, last);
                float2 range = float2(1.0, 0.0);
                for (int cy = first.y; cy <= last.y; cy++) {
                    for (int cx = first.x; cx <= last.x; cx++) {
                        range = combine(range, hizShared[source][(cy - origin.y) * kShared + (cx - origin.x)]);
                    }
                }
                writeLevel(level, int2(x, y), range);
                hizShared[1 - source][(y - levelOrigin.y) * kShared + (x - levelOrigin.x)] = range;
            }
        }
        origin = levelOrigin;
        source = 1 - source;
        GroupMemoryBarrierWithGroupSync();
    }

    // The tile's level-4 texel, for the last workgroup.
    if (firstThread) {
        const float2 value = hizShared[source][0];
        const uint index = uint(tile.y * params.tiles.x + tile.x) * 2u;
        tiles[index].store(asuint(value.x));
        tiles[index + 1u].store(asuint(value.y));
    }
    AllMemoryBarrierWithGroupSync();
    if (firstThread) {
        const uint finished = counter[0].add(1u);
        hizLast = finished == uint(params.tiles.z - 1) ? 1u : 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (hizLast == 0u) {
        return;
    }
    AllMemoryBarrierWithGroupSync();

    // The last workgroup: the levels past 4, from the tiles. A level small enough is kept in
    // groupshared memory for the next; a larger one is reduced straight from the tiles.
    const int2 tileGrid = params.tiles.xy;
    bool held = all(tileGrid <= int2(kShared, kShared));
    if (held) {
        for (int i = local.y * kThreads + local.x; i < tileGrid.x * tileGrid.y; i += kThreads * kThreads) {
            const int2 t = int2(i % tileGrid.x, i / tileGrid.x);
            hizShared[source][t.y * kShared + t.x] = tileValue(t);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    for (int level = kTileLevel + 1; level < params.depth.z; level++) {
        const int2 size = levelSize(level);
        const int2 childSize = levelSize(level - 1);
        const bool keep = all(size <= int2(kShared, kShared));
        const int scale = 1 << (level - kTileLevel);
        for (int i = local.y * kThreads + local.x; i < size.x * size.y; i += kThreads * kThreads) {
            const int2 t = int2(i % size.x, i / size.x);
            float2 range = float2(1.0, 0.0);
            if (held) {
                int2 first, last;
                childRange(t, size, childSize, first, last);
                for (int cy = first.y; cy <= last.y; cy++) {
                    for (int cx = first.x; cx <= last.x; cx++) {
                        range = combine(range, hizShared[source][cy * kShared + cx]);
                    }
                }
            } else {
                // The level-4 texels under t: its box, the last widened to the end.
                const int2 first = t * scale;
                int2 last = first + int2(scale - 1, scale - 1);
                if (t.x == size.x - 1) {
                    last.x = tileGrid.x - 1;
                }
                if (t.y == size.y - 1) {
                    last.y = tileGrid.y - 1;
                }
                for (int cy = first.y; cy <= last.y; cy++) {
                    for (int cx = first.x; cx <= last.x; cx++) {
                        range = combine(range, tileValue(int2(cx, cy)));
                    }
                }
            }
            writeLevel(level, t, range);
            if (keep) {
                hizShared[1 - source][t.y * kShared + t.x] = range;
            }
        }
        held = keep;
        source = 1 - source;
        GroupMemoryBarrierWithGroupSync();
    }
    if (firstThread) {
        counter[0].store(0u);
    }
}

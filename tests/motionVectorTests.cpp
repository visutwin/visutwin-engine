// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
// The CPU half of the motion-vector pass:
//   - MotionHistory: what counts as "the previous frame" (a first visit, the frame after it,
//     a second camera in the same frame, a visit after a gap, a palette or a weight that
//     changed, a shape that changed);
//   - motionPreviousClipFromWorld: the previous view-projection with both frames' jitter taken
//     out, against the projection written out by hand;
//   - motionMorphParams: one list of targets for both frames' weights;
//   - buildMotionPalette: the layout the motion program's vertex stage reads.
#include <array>
#include <cstring>
#include <iostream>
#include <vector>

#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "core/math/vector4.h"
#include "scene/morphInstance.h"
#include "scene/motionHistory.h"
#include "scene/renderer/motionVectorDraw.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    Matrix4 translation(const float x, const float y, const float z)
    {
        return Matrix4::translation(Vector3(x, y, z));
    }

    // NDC x, y of a world point through a view-projection.
    std::array<float, 2> project(const Matrix4& viewProjection, const Vector3& point)
    {
        const Vector4 clip = viewProjection * Vector4(point.getX(), point.getY(), point.getZ(), 1.0f);
        return {clip.getX() / clip.getW(), clip.getY() / clip.getW()};
    }
}

int main()
{
    std::cout << "motion history\n";
    {
        MotionHistory history;
        const Matrix4 a = translation(1.0f, 0.0f, 0.0f);
        const Matrix4 b = translation(2.0f, 0.0f, 0.0f);

        const auto& first = history.update(10, a, nullptr, 0, nullptr, 0);
        check(!first.moved, "a first visit has no previous frame: not moved");
        check(std::memcmp(&first.previousWorld, &a, sizeof(Matrix4)) == 0, "and its previous world is the current one");

        check(!history.update(11, a, nullptr, 0, nullptr, 0).moved, "unchanged in the next frame: not moved");

        const auto& moved = history.update(12, b, nullptr, 0, nullptr, 0);
        check(moved.moved, "a new world transform in the next frame: moved");
        check(std::memcmp(&moved.previousWorld, &a, sizeof(Matrix4)) == 0, "from the transform of the frame before");

        const auto& again = history.update(12, a, nullptr, 0, nullptr, 0);
        check(again.moved && std::memcmp(&again.previousWorld, &a, sizeof(Matrix4)) == 0,
            "a second visit in the same frame gets the same answer");

        check(!history.update(13, b, nullptr, 0, nullptr, 0).moved, "standing where it moved to: not moved");

        check(!history.update(20, a, nullptr, 0, nullptr, 0).moved,
            "visited again after a gap: what it held is not the previous frame, not moved");
        check(history.update(21, b, nullptr, 0, nullptr, 0).moved, "and the frame after that it has one again");

        history.reset();
        check(!history.update(22, a, nullptr, 0, nullptr, 0).moved, "after a reset the next frame draws no motion");
    }
    {
        MotionHistory history;
        const Matrix4 world = Matrix4::identity();
        std::vector<float> palette(32, 0.0f);
        std::vector<float> weights{0.25f, 0.0f};
        history.update(1, world, palette.data(), palette.size(), weights.data(), weights.size());
        check(!history.update(2, world, palette.data(), palette.size(), weights.data(), weights.size()).moved,
            "an unchanged palette and unchanged weights: not moved");

        palette[17] = 3.0f;
        const auto& skinned = history.update(3, world, palette.data(), palette.size(), weights.data(), weights.size());
        check(skinned.moved, "one joint changed: moved");
        check(skinned.previousPalette && skinned.previousPalette[17] == 0.0f, "with the previous frame's palette kept");

        weights[1] = 0.5f;
        const auto& morphed = history.update(4, world, palette.data(), palette.size(), weights.data(), weights.size());
        check(morphed.moved, "one weight changed: moved");
        check(morphed.previousWeights && morphed.previousWeights[1] == 0.0f && morphed.previousPalette[17] == 3.0f,
            "with the previous frame's weights, and the palette of that frame");

        std::vector<float> longer(48, 0.0f);
        check(!history.update(5, world, longer.data(), longer.size(), weights.data(), weights.size()).moved,
            "a palette of another length is another skin: no previous frame");
    }

    std::cout << "\nthe previous projection\n";
    {
        // A perspective projection with a jitter offset in elements (2, 0) and (2, 1) draws a
        // point at its unjittered NDC position minus the offset.
        const auto jittered = [](const float jx, const float jy, const Vector3& eye) {
            Matrix4 projection = Matrix4::perspective(60.0f, 1.5f, 0.1f, 100.0f);
            projection.setElement(2, 0, projection.getElement(2, 0) + jx);
            projection.setElement(2, 1, projection.getElement(2, 1) + jy);
            return projection * translation(eye.getX(), eye.getY(), eye.getZ()).inverse();
        };
        const std::array<float, 4> jitters{0.004f, -0.002f, -0.003f, 0.001f};
        const Matrix4 current = jittered(jitters[0], jitters[1], Vector3(0.0f, 0.0f, 5.0f));
        const Matrix4 previous = jittered(jitters[2], jitters[3], Vector3(0.3f, -0.1f, 5.0f));
        const Matrix4 currentPlain = jittered(0.0f, 0.0f, Vector3(0.0f, 0.0f, 5.0f));
        const Matrix4 previousPlain = jittered(0.0f, 0.0f, Vector3(0.3f, -0.1f, 5.0f));

        const Vector3 nowAt(0.7f, 0.4f, -2.0f);
        const Vector3 wasAt(0.2f, 0.9f, -1.0f);
        const auto unjitteredNow = project(currentPlain, nowAt);
        const auto unjitteredWas = project(previousPlain, wasAt);
        const auto drawnNow = project(current, nowAt);
        check(near(drawnNow[0], unjitteredNow[0] - jitters[0], 1e-5f) && near(drawnNow[1], unjitteredNow[1] - jitters[1], 1e-5f),
            "a jittered projection draws a point at its unjittered position minus the offset");

        const auto folded = project(motionPreviousClipFromWorld(previous, jitters), wasAt);
        check(near(drawnNow[0] - folded[0], unjitteredNow[0] - unjitteredWas[0], 1e-5f) &&
              near(drawnNow[1] - folded[1], unjitteredNow[1] - unjitteredWas[1], 1e-5f),
            "the drawn position minus the folded previous one is the motion between the unjittered images");

        const Matrix4 unchanged = motionPreviousClipFromWorld(previousPlain, {0.0f, 0.0f, 0.0f, 0.0f});
        check(std::memcmp(&unchanged, &previousPlain, sizeof(Matrix4)) == 0, "without jitter the matrix is untouched");
    }

    std::cout << "\nmorph targets of both frames\n";
    {
        const float now[4] = {0.0f, 0.6f, 0.0f, 0.2f};
        const float before[4] = {0.9f, 0.6f, 0.0f, 0.0f};
        MorphInstance::GpuMorphParams params;
        std::array<float, MorphInstance::MAX_ACTIVE_TARGETS> previous{};
        motionMorphParams(now, before, 4, 123, params, previous);
        check(params.activeCount == 3 && params.vertexCount == 123, "the targets active in either frame, and no other");
        check(params.indices[0] == 0 && params.indices[1] == 1 && params.indices[2] == 3, "in target order");
        check(params.weights[0] == 0.0f && params.weights[1] == 0.6f && params.weights[2] == 0.2f, "with this frame's weights");
        check(previous[0] == 0.9f && previous[1] == 0.6f && previous[2] == 0.0f, "and the previous frame's for the same targets");

        std::vector<float> many(12, 0.01f);
        std::vector<float> manyBefore(12, 0.01f);
        many[10] = 1.0f;
        manyBefore[11] = 2.0f;
        motionMorphParams(many.data(), manyBefore.data(), many.size(), 1, params, previous);
        bool has10 = false;
        bool has11 = false;
        for (uint32_t k = 0; k < params.activeCount; ++k) {
            has10 = has10 || params.indices[k] == 10;
            has11 = has11 || params.indices[k] == 11;
        }
        check(params.activeCount == MorphInstance::MAX_ACTIVE_TARGETS && has10 && has11,
            "more than fit: the strongest by either frame's weight are kept");
    }

    std::cout << "\nthe motion palette\n";
    {
        const Matrix4 previousClip = translation(4.0f, 5.0f, 6.0f);
        std::array<float, MorphInstance::MAX_ACTIVE_TARGETS> weights{};
        weights[0] = 0.5f;
        weights[7] = 0.75f;
        std::vector<float> current(32);
        std::vector<float> previous(32);
        for (size_t i = 0; i < 32; ++i) {
            current[i] = static_cast<float>(i);
            previous[i] = 100.0f + static_cast<float>(i);
        }
        std::vector<float> palette;
        buildMotionPalette(palette, previousClip, weights, current.data(), previous.data(), 2);
        check(palette.size() == (2 + 2 * 2) * 16, "two entries, then a pair for each matrix");
        check(palette[12] == 4.0f && palette[13] == 5.0f && palette[14] == 6.0f, "entry 0 is the previous clip-from-local");
        check(palette[16] == 0.5f && palette[23] == 0.75f && palette[24] == 0.0f, "entry 1 starts with the previous weights");
        check(palette[32] == 0.0f && palette[48] == 100.0f, "matrix 0: current, then previous");
        check(palette[64] == 16.0f && palette[80] == 116.0f, "matrix 1 after it");

        buildMotionPalette(palette, previousClip, weights, current.data(), nullptr, 2);
        check(palette[48] == 0.0f && palette[80] == 16.0f, "without a previous palette the current one stands in");

        buildMotionPalette(palette, previousClip, weights, nullptr, nullptr, 0);
        check(palette.size() == 32, "a draw that does not deform carries the two entries alone");
    }

    return finish("motion vectors");
}

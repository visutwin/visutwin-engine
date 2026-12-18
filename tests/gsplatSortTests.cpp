// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.09.2026
//
// The splat sorter's key dot(localCentre, sortDirection) must agree with the world depth up to a
// positive scale and an offset, under NON-uniform scale too (an inverse-model view direction holds
// only under uniform scale).
//
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include "core/math/matrix4.h"
#include "core/math/quaternion.h"
#include "core/math/vector3.h"
#include "scene/gsplat/gsplatInstance.h"
#include "scene/gsplat/gsplatSorter.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    Matrix4 makeTransform(const Vector3& scale, const Vector3& translation, const float yawDegrees)
    {
        return Matrix4::trs(translation,
            Quaternion::fromEulerAngles(0.0f, yawDegrees, 0.0f), scale);
    }

    // Largest deviation between the sorter's key and the true depth after an affine fit, over
    // random local points; zero is an exact ordering.
    float depthError(const Matrix4& model, const Vector3& cameraForward)
    {
        const Vector3 direction = GSplatInstance::sortDirection(model, cameraForward);

        std::mt19937 rng(12345);
        std::uniform_real_distribution<float> dist(-3.0f, 3.0f);

        std::vector<float> keys, truths;
        for (int i = 0; i < 256; ++i) {
            const Vector3 local(dist(rng), dist(rng), dist(rng));
            const Vector3 world = model.transformPoint(local);
            keys.push_back(local.dot(direction));
            truths.push_back(world.dot(cameraForward));
        }

        // Fit the scale and offset the two may differ by; any affine agreement orders correctly.
        const auto range = [](const std::vector<float>& v) {
            float lo = v[0], hi = v[0];
            for (const float x : v) { lo = std::min(lo, x); hi = std::max(hi, x); }
            return std::pair{lo, hi};
        };
        const auto [keyLo, keyHi] = range(keys);
        const auto [trueLo, trueHi] = range(truths);
        const float keySpan = keyHi - keyLo, trueSpan = trueHi - trueLo;
        if (keySpan < 1e-8f || trueSpan < 1e-8f) {
            return 0.0f;
        }

        float worst = 0.0f;
        for (size_t i = 0; i < keys.size(); ++i) {
            const float normalisedKey = (keys[i] - keyLo) / keySpan;
            const float normalisedTruth = (truths[i] - trueLo) / trueSpan;
            worst = std::max(worst, std::abs(normalisedKey - normalisedTruth));
        }
        return worst;
    }
}

int main()
{
    quietPasses();
    const Vector3 forward = Vector3(0.3f, -0.5f, 1.0f).normalized();

    struct Case { const char* name; Vector3 scale; };
    const Case cases[] = {
        {"identity",              {1.0f, 1.0f, 1.0f}},
        {"uniform scale",         {2.5f, 2.5f, 2.5f}},
        {"mirrored",              {1.0f, -1.0f, -1.0f}},
        {"flattened to a plane",  {4.0f, 0.2f, 4.0f}},
        {"strongly anisotropic",  {0.1f, 8.0f, 1.0f}},
    };

    for (const auto& [name, scale] : cases) {
        const Matrix4 model = makeTransform(scale, Vector3(7.0f, -2.0f, 3.0f), 35.0f);
        const float error = depthError(model, forward);
        std::printf("%-24s error %.3e\n", name, static_cast<double>(error));
        check(error < 1e-5f, name);
    }

    // Across camera angles: the error depends on the view direction.
    const Matrix4 flattened = makeTransform({4.0f, 0.2f, 4.0f}, Vector3(0.0f, 0.0f, 0.0f), 0.0f);
    for (int i = 0; i < 16; ++i) {
        const float angle = static_cast<float>(i) * 6.2831853f / 16.0f;
        const Vector3 direction(std::cos(angle), 0.4f, std::sin(angle));
        check(depthError(flattened, direction.normalized()) < 1e-5f, "swept camera angle");
    }

    // The sorter reads the centres in place: no copy, and its owner reference alone keeps them.
    {
        constexpr int kCount = 1000;
        auto centres = std::make_shared<std::vector<float>>();
        for (int i = 0; i < kCount; ++i) {
            centres->insert(centres->end(), {0.0f, 0.0f, static_cast<float>((i * 37) % kCount)});
        }
        const std::weak_ptr<std::vector<float>> watch = centres;
        std::vector<uint32_t> order;
        uint32_t visible = 0;
        {
            GSplatSorter sorter(*centres, centres);
            centres.reset();
            check(!watch.expired(), "the sorter keeps the centres it was given alive");
            // From z = -1 looking down +z: every splat is in front, farthest (largest z) first.
            sorter.setCamera(Vector3(0.0f, 0.0f, -1.0f), Vector3(0.0f, 0.0f, 1.0f));
            for (int i = 0; i < 2000 && !sorter.fetchResult(order, visible); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            bool sorted = order.size() == kCount && visible == kCount;
            const auto locked = watch.lock();
            for (size_t i = 1; sorted && i < order.size(); ++i) {
                sorted = (*locked)[order[i - 1] * 3 + 2] >= (*locked)[order[i] * 3 + 2];
            }
            check(sorted, "and sorts them farthest first from the shared storage");
        }
        check(watch.expired(), "destroyed, it releases them");
    }

    // Many sorters share a bounded pool: every one is served, by no more threads than the bound.
    {
        constexpr int kSorters = 12;
        constexpr int kCount = 20000;
        constexpr float kKeyWidth = 64.0f;
        auto centres = std::make_shared<std::vector<float>>();
        for (int i = 0; i < kCount; ++i) {
            centres->insert(centres->end(), {0.0f, 0.0f, static_cast<float>((i * 7919) % kCount)});
        }
        const auto farthestFirst = [&](const std::vector<uint32_t>& order, const bool alongZ) {
            bool sorted = order.size() == kCount;
            for (size_t i = 1; sorted && i < order.size(); ++i) {
                const float a = (*centres)[order[i - 1] * 3 + 2];
                const float b = (*centres)[order[i] * 3 + 2];
                // The counting sort has fewer keys than splats: neighbours of one key keep any order.
                sorted = alongZ ? a >= b - kKeyWidth : a <= b + kKeyWidth;
            }
            return sorted;
        };
        check(GSplatSorter::liveThreads() == 0, "no sorter, no sort thread");
        {
            std::vector<std::unique_ptr<GSplatSorter>> sorters;
            for (int i = 0; i < kSorters; ++i) {
                sorters.push_back(std::make_unique<GSplatSorter>(*centres, centres));
            }
            // One sorter gets a new camera all the time; the others must still get their turn.
            std::vector<bool> done(kSorters, false);
            std::vector<uint32_t> order;
            uint32_t visible = 0;
            int peakThreads = 0;
            int served = 0;
            bool allSorted = true;
            for (int i = 1; i < kSorters; ++i) {
                sorters[static_cast<size_t>(i)]->setCamera(Vector3(0.0f, 0.0f, -1.0f), Vector3(0.0f, 0.0f, 1.0f));
            }
            for (int spin = 0; spin < 5000 && served < kSorters - 1; ++spin) {
                sorters[0]->setCamera(Vector3(static_cast<float>(spin), 0.0f, -1.0f), Vector3(0.0f, 0.0f, 1.0f));
                peakThreads = std::max(peakThreads, GSplatSorter::liveThreads());
                for (int i = 1; i < kSorters; ++i) {
                    if (!done[static_cast<size_t>(i)] && sorters[static_cast<size_t>(i)]->fetchResult(order, visible)) {
                        done[static_cast<size_t>(i)] = true;
                        ++served;
                        allSorted = allSorted && visible == kCount && farthestFirst(order, true);
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            std::printf("  %d sorters on %d of at most %d threads\n", kSorters, peakThreads, GSplatSorter::maxThreads());
            check(served == kSorters - 1 && allSorted,
                "every sorter is served, each with its own correct order, while one is kept busy");
            check(peakThreads >= 1 && peakThreads <= GSplatSorter::maxThreads(),
                "by no more threads than the bound");

            // A later camera replaces the order: looking the other way reverses it.
            sorters[1]->setCamera(Vector3(0.0f, 0.0f, 2.0f * kCount), Vector3(0.0f, 0.0f, -1.0f));
            bool reversed = false;
            for (int spin = 0; spin < 5000 && !reversed; ++spin) {
                reversed = sorters[1]->fetchResult(order, visible) && farthestFirst(order, false);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(reversed, "a sorter's next camera is sorted too");

            // Destroyed while queued and while being sorted.
            for (auto& sorter : sorters) {
                sorter->setCamera(Vector3(5.0f, 5.0f, 5.0f), Vector3(0.0f, 1.0f, 0.0f));
            }
        }
        check(GSplatSorter::liveThreads() == 0, "the last sorter gone, the pool's threads are too");
    }

    return finish("gsplat sort direction");
}

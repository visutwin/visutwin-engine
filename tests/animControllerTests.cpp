// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.11.2026
//
// The anim controller's clock against its exit times: the time in a state advances at its first
// CLIP's speed (a blend tree's children play at their own), progress is that time over the clip's
// duration, a non-looping state's last frame is shortened in real time, and a transition out of
// START or END (which play nothing) ignores its exit time. dt and the track duration are exact
// binary fractions, so the progress lands exactly on an exit time.

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "framework/anim/binder/animBinder.h"
#include "framework/anim/controller/animController.h"
#include "framework/anim/evaluator/animClip.h"
#include "framework/anim/evaluator/animEvaluator.h"
#include "framework/anim/evaluator/animTrack.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    constexpr float kDt = 1.0f / 16.0f;
    constexpr float kDuration = 4.0f;

    // A binder that resolves nothing: the clips evaluate into no node.
    class NullBinder final : public AnimBinder
    {
    public:
        GraphNode* resolve(const std::string&) override { return nullptr; }
        void unresolve(const std::string&) override {}
    };

    std::shared_ptr<AnimTrack> track(const std::string& name)
    {
        auto result = std::make_shared<AnimTrack>(name, kDuration);
        AnimData times;
        times.components = 1;
        times.data = {0.0f, 2.0f, 4.0f};
        AnimData values;
        // A position curve: three components per key, or the evaluator reads past the end.
        values.components = 3;
        values.data = {0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 2.0f, 2.0f, 2.0f};
        result->addInput(times);
        result->addOutput(values);
        AnimCurve curve;
        curve.nodeName = "path/to/entity";
        curve.propertyPath = "localPosition";
        curve.inputIndex = 0;
        curve.outputIndex = 0;
        curve.interpolation = AnimInterpolation::LINEAR;
        result->addCurve(curve);
        return result;
    }

    struct Rig
    {
        std::unique_ptr<AnimEvaluator> evaluator;
        std::unique_ptr<AnimController> controller;
        AnimParameter blend;
    };

    // States A and B moving to each other on `exitTime` (or A alone), A from its start; A can be a
    // blend tree of two clips, or have its speed set when its track is assigned.
    std::unique_ptr<Rig> createRig(const float speed, const bool loop, const std::optional<float> exitTime,
        const bool blendTree = false, const std::optional<float> assignSpeed = std::nullopt)
    {
        auto rig = std::make_unique<Rig>();
        rig->evaluator = std::make_unique<AnimEvaluator>(std::make_unique<NullBinder>());
        rig->blend.type = AnimParameterType::FLOAT;
        rig->blend.value = 0.5f;

        std::vector<AnimStateDesc> states = {{.name = "START"}, {.name = "A", .speed = speed, .loop = loop},
            {.name = "B", .speed = speed, .loop = loop}};
        if (blendTree) {
            AnimBlendTreeDesc tree;
            tree.type = AnimBlendType::BLEND_1D;
            tree.parameters = {"blend"};
            tree.syncAnimations = true;
            AnimBlendTreeDesc c1;
            c1.name = "c1";
            c1.point = Vector2(0.0f, 0.0f);
            c1.speed = 1.0f;
            AnimBlendTreeDesc c2;
            c2.name = "c2";
            c2.point = Vector2(1.0f, 0.0f);
            c2.speed = 1.0f;
            tree.children = {c1, c2};
            states[1].blendTree = tree;
        }
        std::vector<AnimTransitionDesc> transitions = {{.from = "START", .to = "A"}};
        if (exitTime) {
            transitions.push_back({.from = "A", .to = "B", .exitTime = *exitTime});
            transitions.push_back({.from = "B", .to = "A", .exitTime = *exitTime});
        }
        AnimParameter* blend = &rig->blend;
        rig->controller = std::make_unique<AnimController>(rig->evaluator.get(), states, transitions, true,
            nullptr, [blend](const std::string& name) { return name == "blend" ? blend : nullptr; },
            [](const std::string&) {});
        if (blendTree) {
            rig->controller->assignAnimation("A.c1", track("trackA1"));
            rig->controller->assignAnimation("A.c2", track("trackA2"));
        } else {
            rig->controller->assignAnimation("A", track("trackA"), assignSpeed);
        }
        rig->controller->assignAnimation("B", track("trackB"));
        rig->controller->play("A");
        return rig;
    }

    void updateFrames(AnimController& controller, const int frames, const float dt = kDt)
    {
        for (int i = 0; i < frames; ++i) {
            controller.update(dt);
        }
    }
}

int main()
{
    struct Case
    {
        float speed;
        bool loop;
    };
    for (const Case c : {Case{1.0f, true}, Case{2.0f, true}, Case{0.5f, true}, Case{-2.0f, true},
             Case{2.0f, false}, Case{0.5f, false}}) {
        auto rig = createRig(c.speed, c.loop, 1.0f);
        const int frames = static_cast<int>(std::lround(kDuration / std::abs(c.speed) / kDt));
        updateFrames(*rig->controller, frames - 1);
        const std::string what = " (speed " + std::to_string(c.speed) + ", loop " + std::to_string(c.loop) + ")";
        check(rig->controller->activeStateName() == "A", "still in A the frame before the clip has played once" + what);
        updateFrames(*rig->controller, 1);
        check(rig->controller->activeStateName() == "B", "transitions on an exit time of 1 once the clip has played once" + what);
    }

    // the clips play at their own speed rather than the state's, so the exit time follows the clip
    // speed
    for (const bool loop : {true, false}) {
        {
            auto rig = createRig(2.0f, loop, 1.0f, true);
            const float clipSpeed = rig->evaluator->clips()[0]->speed();
            check(clipSpeed != rig->controller->activeState()->speed(), "blend tree: the clip speed differs from the state's");
            const int frames = static_cast<int>(std::lround(kDuration / std::abs(clipSpeed) / kDt));
            updateFrames(*rig->controller, frames - 1);
            check(rig->controller->activeStateName() == "A", "blend tree: still in A the frame before");
            updateFrames(*rig->controller, 1);
            check(rig->controller->activeStateName() == "B", "blend tree: transitions once its clips have played once");
        }
        {
            auto rig = createRig(1.0f, loop, 1.0f, false, 2.0f);
            const float clipSpeed = rig->evaluator->clips()[0]->speed();
            check(clipSpeed != rig->controller->activeState()->speed(), "assigned speed: the clip speed differs from the state's");
            const int frames = static_cast<int>(std::lround(kDuration / std::abs(clipSpeed) / kDt));
            updateFrames(*rig->controller, frames - 1);
            check(rig->controller->activeStateName() == "A", "assigned speed: still in A the frame before");
            updateFrames(*rig->controller, 1);
            check(rig->controller->activeStateName() == "B", "assigned speed: transitions once the clip has played once");
        }
    }

    {
        auto rig = createRig(2.0f, true, 2.0f);
        const int frames = static_cast<int>(std::lround(2.0f * kDuration / 2.0f / kDt));
        updateFrames(*rig->controller, frames - 1);
        check(rig->controller->activeStateName() == "A", "exit time 2: still in A the frame before");
        updateFrames(*rig->controller, 1);
        check(rig->controller->activeStateName() == "B", "transitions on an exit time of 2 once the clip has played twice");
    }

    {
        auto rig = createRig(2.0f, false, std::nullopt);
        updateFrames(*rig->controller, static_cast<int>(std::lround(2.0f * kDuration / 2.0f / kDt)));
        check(near(rig->controller->activeStateProgress(), 1.0f, 1e-6f),
            "a progress of 1 at the end of a non looping state with a speed other than 1");
    }

    {
        // 0.3 s frames advance the state by 0.15, so the 27th frame overshoots the end of the
        // track and is shortened to the 0.2 s it takes the clip to reach the end
        auto rig = createRig(0.5f, false, std::nullopt);
        updateFrames(*rig->controller, 27, 0.3f);
        check(near(rig->controller->activeStateCurrentTime(), kDuration, 1e-5f),
            "the time in state reaches the end of a non looping state");
        check(near(rig->evaluator->clips()[0]->time(), kDuration, 1e-5f),
            "the clip is advanced to the end on the frame the state finishes");
    }

    // START and END play nothing, so an exit time on a transition out of them could never be met
    struct Control
    {
        const char* from;
        float exitTime;
        bool loop;
    };
    for (const Control c : {Control{"START", 0.5f, true}, Control{"START", 0.5f, false}, Control{"START", 1.0f, true},
             Control{"START", 2.0f, true}, Control{"END", 0.5f, true}}) {
        AnimEvaluator evaluator(std::make_unique<NullBinder>());
        const std::vector<AnimStateDesc> states = {{.name = "START", .loop = c.loop}, {.name = "END", .loop = c.loop},
            {.name = "A"}};
        const std::vector<AnimTransitionDesc> transitions = {{.from = c.from, .to = "A", .exitTime = c.exitTime}};
        AnimController controller(&evaluator, states, transitions, true, nullptr,
            [](const std::string&) -> AnimParameter* { return nullptr; }, [](const std::string&) {});
        controller.assignAnimation("A", track("trackA"));
        // The controller starts in START; END is reached through play(), whose instant transition
        // settles on the first update, so the transition out of END gets the update after it.
        if (std::string_view(c.from) == "START") {
            controller.setPlaying(true);
        } else {
            controller.play(c.from);
            controller.update(kDt);
        }
        check(controller.playing(), std::string("playing from ") + c.from);
        check(controller.activeStateName() == c.from, std::string("in ") + c.from + " before the update");
        controller.update(kDt);
        check(controller.activeStateName() == "A",
            "ignores an exit time of " + std::to_string(c.exitTime) + " on a transition out of " + c.from +
                " (loop " + std::to_string(c.loop) + ")");
    }

    {
        // reversing a finished non-looping clip plays it back from its end, and the state's time
        // runs towards minus the duration and stops there
        auto rig = createRig(1.0f, false, std::nullopt);
        AnimClip* clip = rig->evaluator->clips()[0].get();
        // the clip pauses on the first frame that would take it past its end
        updateFrames(*rig->controller, 65);
        check(near(clip->time(), kDuration, 1e-6f) && !clip->playing(), "the non looping clip stops at its end");
        rig->controller->setPlaybackDirection(-1);
        check(clip->speed() == -1.0f && clip->playing(), "reversing flips the clip speed and resumes it");
        updateFrames(*rig->controller, 16);
        check(near(clip->time(), kDuration - 1.0f, 1e-6f), "it plays back from its end: " + std::to_string(clip->time()));
        check(near(rig->controller->activeStateProgress(), 0.25f, 1e-6f),
            "the progress counts from the end it now plays away from");
        updateFrames(*rig->controller, 50);
        check(near(clip->time(), 0.0f, 1e-6f) && !clip->playing(), "played backwards it stops at its start");
        check(near(rig->controller->activeStateCurrentTime(), -kDuration, 1e-6f),
            "the time in state stops at minus the duration");
        rig->controller->setPlaybackDirection(1);
        updateFrames(*rig->controller, 16);
        check(clip->speed() == 1.0f && near(clip->time(), 1.0f, 1e-6f), "and forwards again from its start");
    }

    {
        // a looping state reversed a quarter of the way in has a quarter left to its exit time of 1
        auto rig = createRig(1.0f, true, 1.0f);
        updateFrames(*rig->controller, 16);
        rig->controller->setPlaybackDirection(-1);
        check(near(rig->controller->activeStateProgress(), 0.75f, 1e-6f), "reversed at 0.25 the progress is 0.75");
        updateFrames(*rig->controller, 15);
        check(rig->controller->activeStateName() == "A", "reversed: still in A the frame before the exit time");
        updateFrames(*rig->controller, 1);
        check(rig->controller->activeStateName() == "B", "reversed: transitions on the exit time");
        const AnimClip* clipB = rig->evaluator->findClip("B");
        // the frame that transitions also advances the new clip by one step
        check(clipB && clipB->speed() == -1.0f && near(clipB->time(), kDuration - kDt, 1e-6f),
            "the next state's clip plays backwards from its end");
    }

    return finish("anim-controller");
}

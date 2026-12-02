// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/math/quaternion.h"
#include "core/math/vector3.h"

namespace visutwin::canvas
{
    struct AnimTransform
    {
        Vector3 position = Vector3(0.0f);
        Quaternion rotation = Quaternion(0.0f, 0.0f, 0.0f, 1.0f);
        Vector3 scale = Vector3(1.0f);
        bool hasPosition = false;
        bool hasRotation = false;
        bool hasScale = false;
        // Morph target weights (glTF "weights" channels) — one float per target.
        std::vector<float> weights;
        bool hasWeights = false;
        // A component property's value (AnimProperty::Value): up to four floats.
        std::array<float, 4> value{};
        int valueComponents = 0;
        bool hasValue = false;
    };

    struct AnimData
    {
        int components = 1;          // values per element (1=scalar, 3=vec3, 4=quat)
        std::vector<float> data;     // flat float array

        size_t count() const { return components > 0 ? data.size() / static_cast<size_t>(components) : 0; }
    };

    /// Decided once in addCurve, so evaluation compares an enum, not strings.
    enum class AnimProperty : uint8_t
    {
        Unknown = 0,
        Position,   // "localPosition"
        Rotation,   // "localRotation"
        Scale,      // "localScale"
        Weights,    // "weights"
        // "localEulerAngles" in degrees: the angles interpolate, then make the rotation.
        EulerAngles,
        // A property of a component other than the entity (AnimCurve::component): its value
        Value
    };

    /// The target key of a curve driving a property of a component (light.color): the node path,
    /// the separator, then "component.property". A key without the separator is a node path.
    inline constexpr char kAnimComponentTargetSeparator = '\x1f';

    /// The parts of a component target key; false for a plain node path.
    inline bool splitAnimComponentTarget(const std::string& key, std::string& nodePath, std::string& component,
        std::string& property)
    {
        const size_t separator = key.find(kAnimComponentTargetSeparator);
        if (separator == std::string::npos) {
            return false;
        }
        nodePath = key.substr(0, separator);
        const std::string rest = key.substr(separator + 1);
        const size_t dot = rest.find('.');
        component = rest.substr(0, dot);
        property = dot == std::string::npos ? std::string() : rest.substr(dot + 1);
        return true;
    }

    enum class AnimInterpolation : uint8_t
    {
        STEP = 0,       // ANIM_INTERPOLATION_STEP
        LINEAR = 1,     // ANIM_INTERPOLATION_LINEAR
        CUBIC = 2       // ANIM_INTERPOLATION_CUBIC
    };

    struct AnimCurve
    {
        // A '/' path of node names from the glTF root (a bare name still resolves by findByName); also
        // the key the evaluator blends on.
        std::string nodeName;
        std::string propertyPath;      // "localPosition", "localRotation", "localScale", "weights"
        // The component whose property the curve drives ("light"), or empty / "entity" for the
        // node's own transform (localPosition, localRotation, localScale, localEulerAngles).
        std::string component;
        size_t inputIndex = 0;         // index into AnimTrack::_inputs
        size_t outputIndex = 0;        // index into AnimTrack::_outputs
        AnimInterpolation interpolation = AnimInterpolation::LINEAR;

        // Filled by AnimTrack::addCurve; whatever the caller wrote here is replaced.
        size_t targetIndex = 0;                         // index into AnimTrack::targets()
        AnimProperty property = AnimProperty::Unknown;  // from propertyPath
    };

    /**
     * One animation event: fired on the AnimComponent under
     * `name` when playback passes `time` (seconds).
     */
    struct AnimEvent
    {
        std::string name;
        float time = 0.0f;
        std::map<std::string, std::string> properties;
    };

    class AnimTrack;

    /// What an anim event handler receives: `entity.anim.on(name, [](const AnimEventFired&) {})`.
    struct AnimEventFired
    {
        const AnimTrack* track = nullptr;
        const AnimEvent* event = nullptr;
    };

    class AnimTrack
    {
    public:
        AnimTrack() = default;
        AnimTrack(std::string name, float duration);

        const std::string& name() const { return _name; }
        void setName(const std::string& value) { _name = value; }

        float duration() const { return _duration; }
        void setDuration(float value) { _duration = value; }

        /// The track's events, kept sorted by time, as AnimEvents sorts them.
        const std::vector<AnimEvent>& events() const { return _events; }
        void setEvents(std::vector<AnimEvent> events);

        // Gives the curve its target index (one per distinct nodeName, first-seen order) and property.
        void addCurve(const AnimCurve& curve);
        void addInput(const AnimData& input) { _inputs.push_back(input); }
        void addOutput(const AnimData& output) { _outputs.push_back(output); }

        const std::vector<AnimCurve>& curves() const { return _curves; }
        const std::vector<AnimData>& inputs() const { return _inputs; }
        const std::vector<AnimData>& outputs() const { return _outputs; }

        /// The distinct node paths the curves drive, in first-seen order.
        const std::vector<std::string>& targets() const { return _targets; }

        /// Process-unique identity of the target list, which evaluators key their mapping on; a copy
        /// gets a new one.
        uint64_t serial() const { return _serial.value; }

        /**
         * Evaluates every curve at `time` into `out[curve.targetIndex]` and marks the target in
         * `touched`; the caller clears the has* flags and marks first. Allocates and hashes nothing.
         */
        void eval(float time, AnimTransform* out, uint8_t* touched) const;

    private:
        static float hermite(float t, float p0, float m0, float p1, float m1);

        struct Serial
        {
            uint64_t value;
            Serial();
            Serial(const Serial&);
            Serial& operator=(const Serial&) { return *this; }   // an assigned-to track keeps its own
        };

        std::string _name;
        float _duration = 0.0f;
        std::vector<AnimCurve> _curves;
        std::vector<AnimData> _inputs;    // keyframe time arrays (shared across curves)
        std::vector<AnimData> _outputs;   // value arrays
        std::vector<std::string> _targets;
        std::vector<AnimEvent> _events;
        std::unordered_map<std::string, size_t> _targetLookup;   // addCurve only
        Serial _serial;
    };
}

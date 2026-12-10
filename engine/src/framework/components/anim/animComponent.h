// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include "framework/anim/evaluator/animTrack.h"
#include "framework/anim/binder/animBinder.h"
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "framework/components/component.h"
#include "framework/anim/state-graph/animStateGraph.h"
#include "animComponentLayer.h"

namespace visutwin::canvas
{
    class GraphNode;
    class MorphInstance;

    /// What AnimComponent::update did with the animation.
    enum class AnimUpdateResult : uint8_t
    {
        EVALUATED = 0,  ///< evaluated and applied
        OFFSCREEN = 1,  ///< skipped: the component is not visible (offscreenUpdate)
        INTERVAL = 2    ///< skipped: not due under the evaluation interval
    };
    /**
     * Drives the entity hierarchy through a state graph of layers, states, transitions and blend
     * trees controlled by named parameters (the legacy single-clip one is AnimationComponent).
     */
    class AnimComponent : public Component
    {
    public:
        AnimComponent(IComponentSystem* system, Entity* entity);
        ~AnimComponent() override;

        void initializeComponentData() override {}
        void cloneFrom(const Component* source) override;


        void loadStateGraph(const AnimStateGraph& stateGraph);
        void removeStateGraph();

        AnimComponentLayer* baseLayer() const
        {
            return _layers.empty() ? nullptr : _layers.front().get();
        }
        AnimComponentLayer* findLayer(const std::string& name) const;
        /**
         * Adds a layer, or returns the one of that name. It starts in START and drives nothing until
         * transitioned to a state. `mask` lists node paths it may drive, `maskSubtrees` paths with
         * everything beneath; both empty drives every node.
         */
        AnimComponentLayer* addLayer(const std::string& name, float weight = 1.0f,
                                     std::unordered_set<std::string> mask = {},
                                     AnimLayerBlendType blendType = AnimLayerBlendType::OVERWRITE,
                                     std::vector<std::string> maskSubtrees = {});
        const std::vector<std::unique_ptr<AnimComponentLayer>>& layers() const { return _layers; }

        /**
         * `path` may name a blend-tree leaf as "State.Leaf"; an empty layer name is the base layer.
         */
        void assignAnimation(const std::string& path, const std::shared_ptr<AnimTrack>& track,
                             const std::string& layerName = {},
                             std::optional<float> speed = std::nullopt,
                             std::optional<bool> loop = std::nullopt);

        // ── Parameters ────────────────────────────────────────────────
        float getFloat(const std::string& name) const;
        void setFloat(const std::string& name, float value);
        int getInteger(const std::string& name) const;
        void setInteger(const std::string& name, int value);
        bool getBoolean(const std::string& name) const;
        void setBoolean(const std::string& name, bool value);
        /** Resets once a transition consumes it. */
        void setTrigger(const std::string& name);
        void resetTrigger(const std::string& name);

        AnimParameter* findParameter(const std::string& name);

        // ── Playback ──────────────────────────────────────────────────
        bool playing() const;
        void setPlaying(bool value);

        /**
         * The playback speed multiplier: 1 is normal speed, 0 pauses. A negative speed plays the
         * animations backwards, firing their events in reverse order; changing the sign reverses from
         * the current position, finished non-looping animations included. Transitions and layer
         * weight blends always advance forwards, at the absolute speed.
         */
        float speed() const { return _speed; }
        void setSpeed(float value);

        /**
         * Off, a layer's weight is its plain contribution; on, the weights driving a node are divided
         * by their total and layers beneath the topmost OVERWRITE drop out (AGENTS.md, animation layers).
         */
        bool normalizeWeights() const { return _normalizeWeights; }
        void setNormalizeWeights(const bool value) { _normalizeWeights = value; }

        /** A layer evaluator's pose sink (AnimEvaluator::setPoseSink). */
        void accumulateLayerPose(size_t layerIndex, size_t slot, const std::string& nodePath,
            const AnimTransform& value);

        bool activate() const { return _activate; }
        void setActivate(const bool value) { _activate = value; }

        /**
         * While no skinned or morphed draw of this entity was seen last frame: FULL updates fully,
         * STATE updates the graph and events but evaluates nothing, NONE does not update. A component
         * animating no skinned or morphed mesh is never visible and should keep FULL.
         */
        AnimOffscreenUpdate offscreenUpdate() const { return _offscreenUpdate; }
        void setOffscreenUpdate(const AnimOffscreenUpdate value) { _offscreenUpdate = value; }

        /**
         * Evaluate every Nth update (the graph and events still update every frame), spread over
         * components by phase; a component seen again evaluates at once.
         */
        int evaluationInterval() const { return _evaluationInterval; }
        void setEvaluationInterval(int value);

        void reset();
        /// Reads visibility and the schedule from the system and engine; without them, visible.
        AnimUpdateResult update(float dt);
        /// `renderVersion`: the frame just drawn (nullopt: visible).
        AnimUpdateResult update(float dt, std::optional<int> renderVersion, uint64_t updateIndex);

    private:
        void consumeTrigger(const std::string& name) { _consumedTriggers.insert(name); }


        std::vector<std::unique_ptr<AnimComponentLayer>> _layers;
        std::unordered_map<std::string, AnimParameter> _parameters;
        std::unordered_set<std::string> _consumedTriggers;

        float _speed = 1.0f;
        bool _activate = true;
        bool _normalizeWeights = false;
        AnimOffscreenUpdate _offscreenUpdate = AnimOffscreenUpdate::FULL;
        int _evaluationInterval = 1;
        // Spreads the components sharing an interval over its frames.
        int _evaluationPhase = 0;
        bool _evaluationOffscreen = false;

        // Per animated node, indexed by slot through _layerSlotTargets so no path is hashed per frame
        // (AGENTS.md, animation evaluation). Binder answers and mask tests are cached per target.
        struct LayerContribution
        {
            AnimTransform value;
            bool present = false;    // this update
        };
        struct TargetValue
        {
            std::string path;
            std::vector<LayerContribution> layers;    // by layer index
            AnimTransform base;
            uint64_t nodeVersion = UINT64_MAX;
            GraphNode* node = nullptr;
            uint64_t morphsVersion = UINT64_MAX;
            std::vector<MorphInstance*> morphs;
            std::vector<uint64_t> maskVersions;       // by layer; drives() answer below
            std::vector<uint8_t> drives;
        };
        std::vector<TargetValue> _targets;
        std::unordered_map<std::string, size_t> _targetLookup;      // a slot's first report only
        std::vector<std::vector<size_t>> _layerSlotTargets;          // [layer][slot] -> target
        std::vector<size_t> _touchedTargets;                         // this update
        std::vector<uint8_t> _targetTouched;
        std::vector<size_t> _activeLayers;                           // writeTarget scratch
        AnimTransform _composeScratch;                               // writeTarget's value
        void clearContributions();
        bool layerDrives(TargetValue& target, size_t layer);
        void writeComponentTarget(TargetValue& target, const std::string& nodePath, const std::string& component,
            const std::string& property);
        // Kept so a clone can load the same graph.
        std::optional<AnimStateGraph> _stateGraph;
        std::unique_ptr<AnimBinder> _binder;   // resolves node paths for the final write

        void composeTargets();
        void writeTarget(TargetValue& target);

        friend class AnimComponentLayer;
    };
}

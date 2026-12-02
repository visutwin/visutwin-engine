// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.10.2026
//
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <SDL3/SDL_events.h>

#include "core/eventHandler.h"
#include "platform/graphics/gpuProfiler.h"
#include "miniStatsGraph.h"
#include "miniStatsText.h"
#include "render2d.h"

namespace visutwin::canvas
{
    class Engine;
    class Layer;
    struct FontResource;

    /// One size of the panel. `width` is the panel's, `height` a row's, in points.
    struct MiniStatsSize
    {
        float width = 128.0f;
        float height = 22.0f;
        float spacing = 0.0f;
        bool graphs = false;
        bool detailed = false;
        bool peak = false;
    };

    /// An extra counter row.
    struct MiniStatsGraphOptions
    {
        std::string name;
        MiniStatsGraph::Sampler sample;
        int decimals = 0;
        std::string units;
        float watermark = 100.0f;
        /// Listed in the User section rather than Engine.
        bool user = false;
    };

    struct MiniStatsOptions
    {
        /// Compact counters; grouped averages; grouped averages with peaks and history.
        std::vector<MiniStatsSize> sizes = {
            {128.0f, 22.0f, 0.0f, false, false, false},
            {176.0f, 20.0f, 0.0f, false, true, false},
            {224.0f, 22.0f, 0.0f, true, true, true}};
        int startSizeIndex = 0;
        /// Text update interval and averaging window; history samples every frame.
        float textRefreshMs = 500.0f;
        bool resourcesEnabled = true;
        bool resourcesCollapsed = true;
        bool cpuEnabled = true;
        float cpuWatermark = 33.0f;
        bool gpuEnabled = true;
        float gpuWatermark = 33.0f;
        /// Predefined counters: "gsplats" (millions drawn) and "compute" (dispatches and passes,
        /// only on a device with compute). An unknown name logs a warning.
        std::vector<std::string> statPresets;
        /// Further counters after Draw calls, Frame, VRAM and the presets.
        std::vector<MiniStatsGraphOptions> stats;
        /// The size index from which the GPU pass, CPU phase and VRAM part rows show.
        int gpuTimingMinSize = 1;
        int cpuTimingMinSize = 1;
        int vramTimingMinSize = 1;
        /// The per-pass GPU timings (null for none this frame); empty means the device's profiler.
        std::function<const std::vector<GpuProfiler::PassTiming>*()> gpuPassTimings;
        /// MSDF fonts for labels and figures; the HUD draws nothing without both.
        const FontResource* regularFont = nullptr;
        const FontResource* boldFont = nullptr;
    };

    /**
     * A realtime performance overlay in the window's bottom-left corner. A click steps through
     * the sizes, or in a detailed size collapses a section; the wheel scrolls a tall panel.
     *
     * Drawn as one draw on the UI layer by the first camera rendering it (ARCHITECTURE.md,
     * examples harness); samples on "postrender". While shown it keeps the GPU profiler on,
     * and hiding or destroying it restores the profiler's previous state. The CPU row is ONE
     * frame's update plus render, the update held back a frame to pair with its render.
     *
     * DEVIATIONS: input only through handleEvent() (no keyboard, no touch drag); the CPU rows
     * are the phases this engine measures; the Resources rows have no uniform-buffer row (the
     * rings are not separate objects).
     */
    class MiniStats
    {
    public:
        MiniStats(const std::shared_ptr<Engine>& engine, MiniStatsOptions options = {});
        ~MiniStats();

        MiniStats(const MiniStats&) = delete;
        MiniStats& operator=(const MiniStats&) = delete;

        /// The overlay and its sampling; hidden it costs nothing and samples nothing.
        void setEnabled(bool value);
        [[nodiscard]] bool enabled() const { return _enabled; }

        void setActiveSizeIndex(int value);
        [[nodiscard]] int activeSizeIndex() const { return _activeSizeIndex; }

        void setResourcesEnabled(bool value);
        [[nodiscard]] bool resourcesEnabled() const { return _resourcesEnabled; }

        /// Sections: 1 CPU, 2 GPU, 3 VRAM, 4 User, 5 Engine, 6 Resources.
        enum Group : int { CPU = 1, GPU = 2, VRAM = 3, USER = 4, ENGINE = 5, RESOURCES = 6 };
        void setGroupCollapsed(int group, bool collapsed);
        [[nodiscard]] bool groupCollapsed(int group) const { return _collapsedGroups.contains(group); }

        /**
         * Mouse events in window points. True for an event the panel takes, which the caller
         * should not act on.
         */
        bool handleEvent(const SDL_Event& event);
        /// The pointer is over the panel, or a press that began on it is still held.
        [[nodiscard]] bool capturesPointer() const { return _enabled && (_hovered || _pressed); }

        /// The panel's rectangle in points from the window's bottom-left corner.
        [[nodiscard]] float panelWidth() const { return _panelWidth; }
        [[nodiscard]] float panelHeight() const { return _panelHeight; }
        [[nodiscard]] float overallHeight() const { return _overallHeight; }
        [[nodiscard]] const std::vector<std::unique_ptr<MiniStatsGraph>>& graphs() const { return _graphs; }
        [[nodiscard]] const Render2d& renderer() const { return *_render2d; }
        [[nodiscard]] const MiniStatsHistory& history() const { return *_history; }
        [[nodiscard]] bool textValid() const { return _text.valid(); }

        /// What a frame does on "postrender", for a caller driving it by hand (tests).
        void postRender();

    private:
        void initGraphs();
        MiniStatsGraph* addGraph(std::unique_ptr<MiniStatsGraph> graph);
        void allocateRow(MiniStatsGraph& graph);
        void removeGraph(MiniStatsGraph* graph);
        void clearSubGraphs(std::map<std::string, MiniStatsGraph*>& map);
        void updateSubStat(std::map<std::string, MiniStatsGraph*>& map, MiniStatsGraph* parent,
                           const std::string& name, float value, const std::string& label,
                           const std::string& units, bool delayed, MiniStatsGraph::Sampler sampler);
        [[nodiscard]] bool isGraphVisible(const MiniStatsGraph& graph) const;
        void resize(float width, float height, bool showGraphs);
        void updateLayout();
        void scroll(float delta);
        void update(float ms, bool sample);
        void render();
        void rebuildGeometry();
        void handleClick(float y);
        [[nodiscard]] bool insidePanel(float x, float y) const;
        [[nodiscard]] const std::vector<GpuProfiler::PassTiming>* passTimings() const;
        void latchCpuTimes();
        [[nodiscard]] GpuProfiler* profiler() const;
        void restoreProfiler();

        std::shared_ptr<Engine> _engine;
        MiniStatsOptions _options;
        std::vector<MiniStatsSize> _sizes;

        std::vector<std::unique_ptr<MiniStatsGraph>> _graphs;   // display order
        std::vector<int> _freeRows;
        int _nextRowIndex = 0;
        std::map<std::string, MiniStatsGraph*> _gpuPassGraphs;
        std::map<std::string, MiniStatsGraph*> _cpuGraphs;
        std::map<std::string, MiniStatsGraph*> _vramGraphs;
        std::map<std::string, MiniStatsGraph*> _resourceGraphs;
        MiniStatsGraph* _cpuGraph = nullptr;
        MiniStatsGraph* _gpuGraph = nullptr;
        MiniStatsGraph* _vramGraph = nullptr;
        MiniStatsGraph* _resourceGraph = nullptr;
        std::set<int> _collapsedGroups;

        bool _resourcesEnabled = true;
        float _resourceElapsed = 0.0f;
        bool _resourcesDue = true;

        std::string _averageLabel;
        int _frameIndex = 0;
        bool _enabled = true;
        bool _showGraphs = false;
        bool _detailed = false;
        bool _showPeak = false;
        bool _geometryDirty = true;
        bool _layoutDirty = true;
        int _activeSizeIndex = 0;
        float _width = 128.0f;
        float _height = 22.0f;
        float _spacing = 0.0f;
        float _scroll = 0.0f;
        float _maxScroll = 0.0f;
        float _overallHeight = 0.0f;
        float _panelWidth = 0.0f;
        float _panelHeight = 0.0f;
        float _canvasWidth = 1.0f;
        float _canvasHeight = 1.0f;
        float _opacity = 0.95f;

        // Frame interval, measured at the hook.
        uint64_t _lastCounter = 0;
        float _frameMs = 0.0f;
        // All of one frame: the update and physics times wait (pending) for their render time.
        float _cpuUpdateMs = 0.0f;
        float _cpuRenderMs = 0.0f;
        float _cpuPhysicsMs = 0.0f;
        float _pendingUpdateMs = 0.0f;
        float _pendingPhysicsMs = 0.0f;
        // The profiler's state before the HUD enabled it.
        bool _profilerWasEnabled = false;
        // This frame's GPU time per pass name, passes sharing a name summed.
        std::map<std::string, float> _passTotals;

        // Pointer state.
        bool _hovered = false;
        bool _pressed = false;
        bool _dragging = false;
        float _pressX = 0.0f;
        float _pressY = 0.0f;

        MiniStatsText _text;
        std::unique_ptr<MiniStatsHistory> _history;
        std::unique_ptr<Render2d> _render2d;
        Layer* _drawLayer = nullptr;
        EventHandlePtr _onPostRender;
    };
}

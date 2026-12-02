// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "renderAction.h"
#include "core/eventHandler.h"

namespace visutwin::canvas
{
    /*
    * The ordered sublayers (opaque and transparent halves of layers) the scene renders.
    */
    class ComponentRegistry;

    class LayerComposition : public EventHandler
    {
    public:
        LayerComposition(const std::string& name = "Untitled"): _name(name) {}
        ~LayerComposition();

        // Appends the layer's opaque sublayer.
        void pushOpaque(const std::shared_ptr<Layer>& layer);

        // Appends the layer's transparent sublayer.
        void pushTransparent(const std::shared_ptr<Layer>& layer);

        // Inserts both sublayers at `index`, opaque first; pair with getTransparentIndex /
        // getOpaqueIndex to slot a layer relative to another.
        void insert(const std::shared_ptr<Layer>& layer, int index);

        /**
         * Inserts ONLY the opaque sublayer at `index`, for a layer whose transparent half must
         * not move with it (the depth layer's grab must follow the skydome's opaque draw).
         */
        void insertOpaque(const std::shared_ptr<Layer>& layer, int index);

        /// Remove both sublayers of `layer`. No-op when absent.
        void remove(const std::shared_ptr<Layer>& layer);

        const std::vector<RenderAction*>& renderActions();
        int getOpaqueIndex(const std::shared_ptr<Layer>& layer) const;
        int getTransparentIndex(const std::shared_ptr<Layer>& layer) const;
        std::shared_ptr<Layer> getLayerById(int layerId) const;
        std::shared_ptr<Layer> getLayerByName(const std::string& name) const;
        bool isEnabled(const Layer* layer, bool transparent) const;
        /// Negative when a transparent sublayer of `layersA` draws after every one of `layersB`,
        /// positive for the reverse, 0 on a tie. Ids the composition lacks count for nothing.
        int sortTransparentLayers(const std::vector<int>& layersA, const std::vector<int>& layersB) const;
        void markDirty() { _dirty = true; }
        /// The layers, each once per sublayer it has in the composition, in draw order.
        const std::vector<std::shared_ptr<Layer>>& layerList() const { return _layerList; }

        /// Whose cameras the render actions are built from (the scene's engine).
        void setComponentRegistry(ComponentRegistry* registry)
        {
            _componentRegistry = registry;
            _dirty = true;
        }

    private:
        ComponentRegistry* _componentRegistry = nullptr;
        bool isSublayerAdded(const std::shared_ptr<Layer>& layer, bool transparent) const;

        void updateLayerMaps();
        void rebuildRenderActions();
        void clearRenderActions();

        std::string _name;

        bool _dirty = true;

        std::vector<std::shared_ptr<Layer>> _layerList;

        // Per sublayer: true for the transparent half.
        std::vector<bool> _subLayerList;

        // Per sublayer: whether it is rendered.
        std::vector<bool> _subLayerEnabled;

        std::vector<RenderAction*> _renderActions;
        size_t _lastCameraFingerprint = 0;

        std::unordered_map<int, int> _opaqueOrder;

        std::unordered_map<int, int> _transparentOrder;

        std::map<std::shared_ptr<Layer>, int> _layerTransparentIndexMap;

        std::map<std::shared_ptr<Layer>, int> _layerOpaqueIndexMap;

        std::map<int, std::shared_ptr<Layer>> _layerIdMap;

        std::map<std::string, std::shared_ptr<Layer>> _layerNameMap;
    };
}

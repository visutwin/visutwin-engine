// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.07.2026
//
#pragma once

#include <memory>
#include <vector>

#include "core/eventHandler.h"
#include "core/math/color.h"
#include "framework/ownedEntity.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class Engine;
    class Entity;
    class Layer;
    class MeshInstance;
    class RenderPassShaderQuad;
    class RenderTarget;
    class StandardMaterial;
    class Texture;

    /**
     * @brief Renders colored outlines around selected entities.
     * @ingroup group_framework
     *
     * Renders flat silhouettes of the added entities offscreen, dilates them in two separable
     * passes and blends the result over the back buffer as append passes. Call frameUpdate()
     * before each Engine::render().
     *
     * DEVIATION: unlit clone mesh instances (sharing mesh and node) on a layer of their own,
     * blended after the frame, where upstream re-renders the originals through a shader pass
     * and blends before a chosen layer.
     */
    class OutlineRenderer
    {
    public:
        /// layerId must not collide with existing layers (defaults 1-5).
        explicit OutlineRenderer(Engine* engine, int layerId = 100);
        ~OutlineRenderer();

        OutlineRenderer(const OutlineRenderer&) = delete;
        OutlineRenderer& operator=(const OutlineRenderer&) = delete;

        /// Adds an entity, and with `recursive` its descendants.
        void addEntity(Entity* entity, const Color& color, bool recursive = true);

        void removeEntity(Entity* entity);

        void removeAllEntities();

        /// Syncs the outline camera with the scene camera and resizes targets. Before render().
        void frameUpdate(Entity* sceneCameraEntity);

    private:
        void setPassesRegistered(bool value);
        void collectClones(Entity* entity, const Color& color, bool recursive, std::vector<Entity*>& sources,
            std::vector<std::unique_ptr<MeshInstance>>& clones,
            std::vector<std::shared_ptr<StandardMaterial>>& materials);
        void resizeTargets(uint32_t width, uint32_t height);

        Engine* _engine = nullptr;

        std::shared_ptr<Layer> _layer;
        OwnedEntity _cameraEntity;
        CameraComponent* _cameraComponent = nullptr;

        std::shared_ptr<Texture> _colorTexture;
        std::shared_ptr<Texture> _tempTexture;
        std::shared_ptr<RenderTarget> _renderTarget;
        std::shared_ptr<RenderTarget> _tempRenderTarget;

        std::shared_ptr<RenderPassShaderQuad> _extendHorizontalPass;
        std::shared_ptr<RenderPassShaderQuad> _extendVerticalPass;
        std::shared_ptr<RenderPassShaderQuad> _blendPass;

        struct OutlinedEntity
        {
            Entity* entity = nullptr;
            std::vector<std::unique_ptr<MeshInstance>> clones;
            std::vector<std::shared_ptr<StandardMaterial>> materials;
            // A clone shares its source's node, so the record goes when any source is destroyed.
            std::vector<EventHandlePtr> destroyHandles;
        };
        std::vector<OutlinedEntity> _outlined;
        bool _passesRegistered = false;
    };
}

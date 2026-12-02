// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
// One interactive part of a gizmo: an entity drawing unit primitives through a GizmoMaterial, and
// the TriData it is picked against. An occluded colour adds a pass drawn first without depth test.
//
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/math/color.h"
#include "core/math/vector3.h"
#include "framework/gizmo/gizmoConstants.h"
#include "framework/gizmo/triData.h"
#include "platform/graphics/constants.h"

namespace visutwin::canvas
{
    class Engine;
    class Entity;
    class GizmoMaterial;
    class GraphicsDevice;
    class Mesh;
    class MeshInstance;
    class RenderComponent;
    struct PrimitiveGeometry;

    /// The colours are POINTERS into a gizmo theme, so a theme change reaches the shape.
    struct ShapeArgs
    {
        GizmoAxis axis = GizmoAxis::X;
        Vector3 position = Vector3(0.0f);
        Vector3 rotation = Vector3(0.0f);   ///< Euler angles in degrees
        Vector3 scale = Vector3(1.0f);
        bool disabled = false;
        bool visible = true;
        std::vector<int> layers;
        const Color* defaultColor = nullptr;
        const Color* hoverColor = nullptr;
        const Color* disabledColor = nullptr;
        /// Null for no occluded pass.
        const Color* occludedColor = nullptr;
        std::optional<CullMode> cull;
        /// Unset or not positive: interpolated depth; a positive value writes that depth (planes: 1).
        std::optional<float> depth;
    };

    class Shape
    {
    public:
        Shape(Engine* engine, const std::string& name, const ShapeArgs& args);
        virtual ~Shape();

        Shape(const Shape&) = delete;
        Shape& operator=(const Shape&) = delete;

        GizmoAxis axis() const { return _axis; }

        virtual bool isPlane() const { return false; }

        /// Owned by the shape until `takeEntity()` hands it to a parent.
        Entity* entity() const { return _entity; }
        std::unique_ptr<Entity> takeEntity();

        const std::vector<const TriData*>& triData() const { return _triData; }
        /// The visible pass's mesh instances, which picking reports.
        const std::vector<MeshInstance*>& meshInstances() const { return _meshInstances; }
        /// One per visible one, or none without an occluded colour.
        const std::vector<MeshInstance*>& occludedMeshInstances() const { return _occludedMeshInstances; }
        bool ownsMeshInstance(const MeshInstance* meshInstance) const;
        /// Moves when replaceMeshes rebuilds the mesh instances: a holder of their pointers re-collects.
        uint32_t meshVersion() const { return _meshVersion; }

        bool disabled() const { return _disabled; }
        void setDisabled(bool value);

        bool visible() const { return _visible; }
        virtual void setVisible(bool value);

        /// A factor of the alpha of every colour.
        float fade() const { return _fade; }
        void setFade(float value);

        virtual void hover(bool state);
        bool hovered() const { return _hovered; }

        /// Polygon offset of the visible pass; positive is away from the camera.
        void setDepthBias(float value);
        float depthBias() const;
        void setDepthWrite(bool value);
        bool depthWrite() const;

        const std::shared_ptr<GizmoMaterial>& material() const { return _material; }
        const std::shared_ptr<GizmoMaterial>& occludedMaterial() const { return _occludedMaterial; }

    protected:
        void createRenderComponent(Entity* entity, const std::vector<std::shared_ptr<Mesh>>& meshes);

        /// Keeps each instance's visibility. DEVIATION: the instances are rebuilt, MeshInstance
        /// having no mesh setter.
        void replaceMeshes(Entity* entity, const std::vector<std::shared_ptr<Mesh>>& meshes);

        /// Each mesh's occluded pass first; `visibility` per pair (the shape's past its end).
        void addMeshInstances(RenderComponent* render, Entity* entity,
            const std::vector<std::shared_ptr<Mesh>>& meshes, const std::vector<bool>& visibility);

        std::shared_ptr<Mesh> createMesh(const PrimitiveGeometry& geometry) const;

        TriData* addTriData(const PrimitiveGeometry& geometry, int priority = 0);

        virtual void update();

        /// The colour of the current state, its alpha scaled by the fade and `factor`.
        Color stateColor(float factor = 1.0f) const;

        Entity* createChild(Entity* parent, const std::string& name) const;

        Engine* _engine = nullptr;
        std::shared_ptr<GraphicsDevice> _device;
        GizmoAxis _axis = GizmoAxis::X;

        Vector3 _position = Vector3(0.0f);
        Vector3 _rotation = Vector3(0.0f);
        Vector3 _scale = Vector3(1.0f);
        std::vector<int> _layers;

        std::shared_ptr<GizmoMaterial> _material;
        bool _disabled = false;
        bool _visible = true;
        const Color* _defaultColor = &Color::WHITE;
        const Color* _hoverColor = &Color::BLACK;
        const Color* _disabledColor = &GIZMO_COLOR_GRAY;
        const Color* _occludedColor = nullptr;
        std::shared_ptr<GizmoMaterial> _occludedMaterial;
        bool _hovered = false;
        float _fade = 1.0f;
        CullMode _cull = CullMode::CULLFACE_BACK;
        float _depth = -1.0f;

        Entity* _entity = nullptr;
        std::unique_ptr<Entity> _ownedEntity;

        std::vector<const TriData*> _triData;
        std::vector<std::unique_ptr<TriData>> _triDataStore;
        std::vector<MeshInstance*> _meshInstances;
        std::vector<MeshInstance*> _occludedMeshInstances;
        uint32_t _meshVersion = 0;
    };
}

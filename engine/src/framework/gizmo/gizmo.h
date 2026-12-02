// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
// The base of every gizmo: a widget in its own Layer acting on the attached nodes, kept a constant
// size on screen and picked by its shapes' triangles. It drives itself from the engine's `update`,
// `prerender` and mouse events; a press goes to the first-created gizmo it hits.
//
// Events: `pointer:down` / `pointer:move` / `pointer:up` (float x, float y, MeshInstance*, null off
// the gizmo), `position:update` (Vector3), `rotation:update` (Euler Vector3), `scale:update`
// (float), `nodes:attach`, `nodes:detach` and `render:update`.
//
#pragma once

#include <array>
#include <climits>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "framework/destroyWatch.h"
#include "framework/ownedEntity.h"
#include "core/eventHandler.h"
#include "core/math/quaternion.h"
#include "core/math/vector3.h"
#include "core/shape/ray.h"
#include "framework/gizmo/gizmoConstants.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class Engine;
    class Entity;
    class GraphNode;
    class Layer;
    class MeshInstance;
    class Shape;

    /// The world size that keeps a gizmo the same size on screen, never below 1e-4.
    float gizmoViewportScale(bool perspective, float fovDegrees, float forwardDistance, float orthoHeight, float size);

    /// The quaternion's Euler angles, in degrees.
    Vector3 gizmoEulerAngles(const Quaternion& q);

    class Gizmo : public EventHandler
    {
    public:
        static constexpr const char* EVENT_POINTERDOWN = "pointer:down";
        static constexpr const char* EVENT_POINTERMOVE = "pointer:move";
        static constexpr const char* EVENT_POINTERUP = "pointer:up";
        static constexpr const char* EVENT_POSITIONUPDATE = "position:update";
        static constexpr const char* EVENT_ROTATIONUPDATE = "rotation:update";
        static constexpr const char* EVENT_SCALEUPDATE = "scale:update";
        static constexpr const char* EVENT_NODESATTACH = "nodes:attach";
        static constexpr const char* EVENT_NODESDETACH = "nodes:detach";
        static constexpr const char* EVENT_RENDERUPDATE = "render:update";

        /// A layer inserted at `layerIndex` that clears depth and draws on top (transform gizmos);
        /// with `depth` it keeps the scene depth and sorts manually (overlay gizmos).
        static std::shared_ptr<Layer> createLayer(Engine* engine, const std::string& layerName = "Gizmo",
                                                  int layerIndex = INT_MAX, bool depth = false);

        Gizmo(CameraComponent* camera, std::shared_ptr<Layer> layer, const std::string& name = "gizmo");
        ~Gizmo() override;

        Gizmo(const Gizmo&) = delete;
        Gizmo& operator=(const Gizmo&) = delete;

        bool enabled() const;
        void setEnabled(bool state);

        /// Left, middle and right: which buttons interact.
        std::array<bool, 3>& mouseButtons() { return _mouseButtons; }

        const std::shared_ptr<Layer>& layer() const { return _layer; }
        /// Moves the gizmo's meshes to `layer`; the camera keeps the old one only for other gizmos.
        virtual void setLayer(const std::shared_ptr<Layer>& layer);

        CameraComponent* camera() const { return _camera; }
        void setCamera(CameraComponent* camera);

        GizmoSpace coordSpace() const { return _coordSpace; }
        virtual void setCoordSpace(GizmoSpace value);

        float size() const { return _size; }
        void setSize(float value);

        /// The world scale the size resolves to this frame.
        float worldScale() const { return _scale; }

        const std::vector<GraphNode*>& nodes() const { return _nodes; }
        Entity* root() const { return _root.get(); }
        Engine* engine() const { return _engine; }

        /// Unused (no DOM event to cancel); kept for the API.
        bool preventDefault = true;

        /// Attach the gizmo to nodes. An empty list is ignored.
        void attach(const std::vector<GraphNode*>& nodes);
        void attach(GraphNode* node);
        void detach();

        virtual void prerender() {}
        virtual void update();

        /// Releases every entity, layer slot and subscription; the destructor and the engine's
        /// `destroy` event call it.
        virtual void destroy();

        /// The pointer entry points the mouse drives (button 0 left, 1 middle, 2 right). `press`
        /// is MouseEvent::serial: the first gizmo it hits claims it; 0 claims nothing.
        void pointerDown(float x, float y, int button, uint64_t press = 0);
        void pointerMove(float x, float y);
        void pointerUp(float x, float y, int button);
        /// Ends a drag without a hit, as a cancelled pointer does (the window losing focus).
        void pointerCancel();

        /// The first mesh instance of the nearest (or highest priority) shape at (x, y), or null.
        MeshInstance* getSelection(float x, float y) const;

        /// Makes a shape pickable; its owner removes it before freeing it.
        void addIntersectShape(Shape* shape) { _intersectShapes.push_back(shape); }
        void removeIntersectShape(const Shape* shape);

    protected:
        /// Whether the gizmo shows only with attached nodes (a shape gizmo draws without).
        virtual bool requiresNodes() const { return true; }

        /// The world scale keeping geometry at `position` a constant size on screen.
        float getScreenScale(const Vector3& position) const;

        /// The pointer ray through `mouseWPos`: from the camera in perspective, along its
        /// forward from behind the scene in orthographic.
        Ray createRay(const Vector3& mouseWPos) const;

        Vector3 facingDir() const;
        Vector3 cameraDir() const;

        void updatePosition();
        /// Turn and scale the root to the nodes and the camera. The base constructor calls
        /// updateScale() before a subclass exists, so an override restores the root's scale itself.
        virtual void updateRotation();
        virtual void updateScale();

        /// The axes of the root entity in world space.
        Vector3 rootRight() const;
        Vector3 rootUp() const;
        Vector3 rootForward() const;
        Vector3 rootPosition() const;
        Quaternion rootRotation() const;

        Vector3 cameraPosition() const;
        Vector3 cameraForward() const;
        Vector3 cameraRightAxis() const;
        Vector3 cameraUpAxis() const;
        Quaternion cameraRotation() const;

        float _size = 1.0f;
        float _scale = 1.0f;
        GizmoSpace _coordSpace = GizmoSpace::World;
        Engine* _engine = nullptr;
        std::array<bool, 3> _mouseButtons = {true, true, true};
        CameraComponent* _camera = nullptr;
        std::shared_ptr<Layer> _layer;
        bool _renderUpdate = false;
        std::vector<GraphNode*> _nodes;
        OwnedEntity _root;
        std::vector<Shape*> _intersectShapes;

    private:
        void addLayerToCamera();
        void removeLayerFromCamera();
        void watchNodes();
        void unwatchNodes();
        void onNodeDestroyed(GraphNode* node);

        std::vector<EventHandlePtr> _handles;
        std::vector<EventHandlePtr> _nodeHandles;
        DestroyWatch _cameraDestroyed;
        bool _destroyed = false;
        bool _captured = false;
        bool _held = false;
        // The enabled state last asked for; a layer or camera change keeps it.
        bool _enabledRequested = true;
    };
}

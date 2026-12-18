// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2025
//
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/eventHandler.h"
#include "core/tags.h"
#include "core/math/quaternion.h"

namespace visutwin::canvas
{
    class GraphNodeTransformHook;

    /**
     * @brief Hierarchical scene graph node with local/world transforms and parent-child relationships.
     * @ingroup group_scene_renderer
     */
    class GraphNode : public EventHandler
    {
    public:
        explicit GraphNode(const std::string& name = "Untitled")
            : _name(name), _tags(this), _localScale(1, 1, 1),
              _localTransform(Matrix4::identity()), _worldTransform(Matrix4::identity()) {}
        virtual ~GraphNode();

        GraphNode(const GraphNode&) = delete;
        GraphNode& operator=(const GraphNode&) = delete;
        GraphNode(GraphNode&&) = delete;
        GraphNode& operator=(GraphNode&&) = delete;

        const std::string& name() const { return _name; }
        void setName(const std::string& name) { _name = name; }

        Tags& tags() { return _tags; }
        const Tags& tags() const { return _tags; }

        Quaternion rotation();
        void setRotation(const Quaternion& rotation);
        void setLocalRotation(const Quaternion& rotation);

        /// Points the node's -Z at the target. `up` only resolves roll; a fallback axis is used
        /// when it is parallel to the view direction.
        void lookAt(const Vector3& target, const Vector3& up = Vector3(0.0f, 1.0f, 0.0f));
        void lookAt(float tx, float ty, float tz, float ux = 0.0f, float uy = 1.0f, float uz = 0.0f);

        const Matrix4& worldTransform();

        const Vector3& localPosition() const { return _localPosition; }
        const Quaternion& localRotation() const { return _localRotation; }
        const Vector3& localScale() const { return _localScale; }
        void setLocalScale(float x, float y, float z);
        void setLocalScale(const Vector3& scale);

        void setLocalEulerAngles(float x, float y, float z);

        /// Rotates about the WORLD axes by XYZ Euler degrees (composes on the left, unlike
        /// rotateLocal).
        void rotate(float x, float y, float z);
        void rotate(const Vector3& eulerAngles);

        /// Rotates about the node's own axes by XYZ Euler degrees.
        void rotateLocal(float x, float y, float z);

        void translateLocal(float x, float y, float z);

        void setLocalPosition(float x, float y, float z);
        void setLocalPosition(const Vector3& position);

        /// World-space position; read-only (set it with setPosition).
        const Vector3 position();

        void setPosition(float x, float y, float z);
        void setPosition(const Vector3& position);

        void addChild(std::unique_ptr<GraphNode> node);

        /// Adopts a heap-allocated node, MOVING it from its current parent if it has one (enable
        /// state is notified only when it actually changes). Prefer the unique_ptr overload.
        void addChild(GraphNode* node);

        /// The children in order, with the holes removals leave closed. A loop whose body may
        /// remove a sibling sees a null entry, never a shift: check for null and do not call
        /// children() on this node again inside the loop.
        const std::vector<std::unique_ptr<GraphNode>>& children() const
        {
            if (_childHoles != 0) {
                compactChildren();
            }
            return _children;
        }

        /// Visits the children WITHOUT closing holes, for a walk that may run inside someone
        /// else's loop over children().
        template <class Visitor>
        void forEachChild(Visitor&& visit) const
        {
            for (size_t i = 0; i < _children.size(); ++i) {
                if (GraphNode* child = _children[i].get()) {
                    visit(child);
                }
            }
        }

        GraphNode* findByName(const std::string& name);

        std::vector<GraphNode*> find(const std::function<bool(GraphNode*)>& predicate);

        bool isDescendantOf(const GraphNode* node) const;

        GraphNode* parent() const { return _parent; }

        /// Detaches a child and hands ownership to the caller; the subtree is disabled.
        [[nodiscard]] std::unique_ptr<GraphNode> removeChild(GraphNode* child);

        [[nodiscard]] std::unique_ptr<GraphNode> remove();

        bool enabled() const { return _enabled && _enabledInHierarchy; }

        /// The node's own enabled flag, ignoring the hierarchy.
        bool enabledLocal() const { return _enabled; }

        void setEnabled(bool value);

        /// For root nodes, which have no parent.
        void setEnabledInHierarchy(bool value) { _enabledInHierarchy = value; }

        /// Routes this node's sync, setPosition and setLocalPosition through `hook` until it is
        /// removed with nullptr (graphNodeTransformHook.h).
        void setTransformHook(GraphNodeTransformHook* hook);
        GraphNodeTransformHook* transformHook() const { return _transformHook; }

        int aabbVer() const { return _aabbVer;}
        /// Marks this node as one a mesh instance's bounds are read through, so moving it bumps
        /// the CullVersion: of the layers in `layerBits` (CullVersion::layerBit) once any is
        /// named, of every layer until then. Never cleared.
        void markCullRelevant(const uint64_t layerBits = 0) { _cullRelevant = true; _cullLayers |= layerBits; }
        bool cullRelevant() const { return _cullRelevant; }
        uint64_t cullLayers() const { return _cullLayers; }
        int graphDepth() const { return _graphDepth; }
        float worldScaleSign();

        /// renderVersion of the last frame a skinned or morphed instance on this node or a
        /// descendant was drawn; -1 before the first. AnimComponent's offscreen update reads it.
        int deformedRenderVersion() const { return _deformedRenderVersion; }
        /// Marks this node and its ancestors; stops at the first already marked this frame.
        void markDeformedRendered(const int renderVersion)
        {
            for (GraphNode* node = this; node && node->_deformedRenderVersion != renderVersion;
                 node = node->_parent) {
                node->_deformedRenderVersion = renderVersion;
            }
        }

    protected:
        virtual void onHierarchyStateChanged(bool enabled);

        /// Called as the node is inserted under a parent, before its subtree's enabled state
        /// is worked out (Entity lists the subtree's components with the engine here).
        virtual void onInsertedIntoParent() {}

        void notifyHierarchyStateChanged(GraphNode* node, bool enabled);

    private:
        friend class GraphNodeTransformHook;

        void defaultSync();
        void defaultSetPosition(const Vector3& position);
        void defaultSetLocalPosition(const Vector3& position);

        void dirtifyLocal();

        void dirtifyWorld();

        void unfreezeParentToRoot();

        void dirtifyWorldInternal();

        void sync();

        void fireOnHierarchy(const std::string& name, const std::string& nameHierarchy, GraphNode* parent);

        void validateInsertChild(const GraphNode* node) const;

        void onInsertChild(GraphNode* node);

        /// `disableDetached` false leaves the hierarchy state alone for a move.
        std::unique_ptr<GraphNode> detachChild(GraphNode* child, bool disableDetached);

        void updateGraphDepth();

        std::string _name;

        Tags _tags;

        // Local space properties of transform
        Vector3 _localPosition;
        Quaternion _localRotation;
        Vector3 _localScale;

        Vector3 _position;

        // Transform matrices
        Matrix4 _localTransform;
        Matrix4 _worldTransform;

        // Cached with the world transform: rotation() is called often and the decomposition
        // is not cheap.
        Quaternion _worldRotation;

        // Version tracking
        int _aabbVer = 0;
        int _worldScaleSign = 0;

        GraphNode* _parent = nullptr;
        // May hold null holes after a removal; see children().
        mutable std::vector<std::unique_ptr<GraphNode>> _children;
        mutable size_t _childHoles = 0;
        // Index in _parent->_children.
        size_t _slotInParent = 0;
        void compactChildren() const;
        size_t childSlot(const GraphNode* child) const;
        int _graphDepth = 0;
        int _deformedRenderVersion = -1;

        bool _dirtyLocal = false;
        bool _dirtyWorld = false;
        bool _dirtyNormal = true;
        bool _dirtyWorldRotation = true;
        bool _frozen = false;
        bool _cullRelevant = false;
        uint64_t _cullLayers = 0;

        bool _scaleCompensation = false;

        bool _enabled = true;
        bool _enabledInHierarchy = false;

        GraphNodeTransformHook* _transformHook = nullptr;
    };
}

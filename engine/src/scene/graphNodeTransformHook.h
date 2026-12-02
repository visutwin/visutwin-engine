// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.09.2026
//
// A transform computed by something other than the node: a UI element's world transform comes
// from its anchors, parent element and screen, and setting its position re-derives its margins.
//
#pragma once

#include "graphNode.h"

namespace visutwin::canvas
{
    class GraphNodeTransformHook
    {
    public:
        virtual ~GraphNodeTransformHook() = default;

        /// Replaces GraphNode's sync; called after the parent's world transform is synced.
        virtual void syncTransform(GraphNode& node) = 0;

        /// In place of GraphNode::setPosition / setLocalPosition.
        virtual void setNodePosition(GraphNode& node, const Vector3& position) = 0;
        virtual void setNodeLocalPosition(GraphNode& node, const Vector3& position) = 0;

    protected:
        // The node's own sync, position setters and fields.
        static void defaultSync(GraphNode& node) { node.defaultSync(); }
        static void defaultSetPosition(GraphNode& node, const Vector3& p) { node.defaultSetPosition(p); }
        static void defaultSetLocalPosition(GraphNode& node, const Vector3& p) { node.defaultSetLocalPosition(p); }

        static Matrix4& localTransform(GraphNode& node) { return node._localTransform; }
        static Matrix4& worldTransformStorage(GraphNode& node) { return node._worldTransform; }
        static Vector3& localPositionStorage(GraphNode& node) { return node._localPosition; }
        static bool& dirtyLocal(GraphNode& node) { return node._dirtyLocal; }
        static bool& dirtyWorld(GraphNode& node) { return node._dirtyWorld; }
        static void dirtifyLocal(GraphNode& node) { node.dirtifyLocal(); }
        static void dirtifyWorld(GraphNode& node) { node.dirtifyWorld(); }
    };
}

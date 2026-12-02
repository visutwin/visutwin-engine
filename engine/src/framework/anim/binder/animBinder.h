// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace visutwin::canvas
{
    class GraphNode;
    class MorphInstance;

    class AnimBinder
    {
    public:
        virtual ~AnimBinder() = default;

        virtual GraphNode* resolve(const std::string& path) = 0;
        virtual void unresolve(const std::string& path) = 0;

        /// Changes whenever an earlier resolve() or resolveMorphInstances() answer may no longer hold
        /// (an unresolve): the evaluator and AnimComponent re-resolve only when it moves.
        virtual uint64_t version() const { return 0; }

        /// Morph instances animated by a "weights" channel targeting the node at
        /// `path` (the glTF mesh node). Default: none.
        virtual std::vector<MorphInstance*> resolveMorphInstances(const std::string& path)
        {
            (void)path;
            return {};
        }
    };
}

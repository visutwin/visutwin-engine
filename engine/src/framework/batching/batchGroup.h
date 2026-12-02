// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.03.2026
//
#pragma once

#include <string>
#include <vector>

namespace visutwin::canvas
{
    /**
     * A batch group's recipe: prepare() merges the mesh instances tagged with its id, per material.
     */
    struct BatchGroup
    {
        static constexpr int NOID = -1;

        int id = NOID;
        std::string name;

        /** Transforms may change per frame (a dynamic batch with a matrix palette). */
        bool dynamic = false;

        /** Largest dimension of a batch's bounds; 0 = no limit. */
        float maxAabbSize = 0.0f;

        std::vector<int> layers;

        BatchGroup() = default;

        BatchGroup(int id, const std::string& name, bool dynamic = false,
                   float maxAabbSize = 0.0f, const std::vector<int>& layers = {})
            : id(id), name(name), dynamic(dynamic), maxAabbSize(maxAabbSize), layers(layers) {}
    };
}

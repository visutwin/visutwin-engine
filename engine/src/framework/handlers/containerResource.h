// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 20.12.2025
//
#pragma once
#include <framework/entity.h>

#include <string>
#include <utility>

namespace visutwin::canvas
{
    /**
     * Container for a list of animations, textures, materials, renders and a model
     */
    class ContainerResource
    {
    public:
        virtual ~ContainerResource() = default;

        /// A new entity tree of the model. Every entity of it remembers that it came from the model
        /// (Entity::fromAsset), and the root the model's file (Entity::sourceAsset).
        virtual Entity* instantiateRenderEntity() = 0;

        /// The file the model was read from (empty for one built in memory).
        const std::string& sourceFile() const { return _sourceFile; }
        void setSourceFile(std::string file) { _sourceFile = std::move(file); }

    protected:
        /// Marks a new instance: its entities as the model's, its root with the file.
        void markInstance(Entity* root) const;

    private:
        std::string _sourceFile;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
// A scene saved to a JSON document and loaded back, through the property table: every entity
// with the writable properties of each type it carries (by qualified name, as the text
// formatPropertyValue writes), the components to add, the scene's settings, and what no
// property holds: the standard materials, the images they and the decals read (by file), the
// meshes built in code (embedded), and the models a tree was instantiated from (by file, with
// the edits made to the model's entities). Anything else (other material types, scripts but the
// camera controls, textures with no file, skinned or morphed meshes) is left out with a warning.
//
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace visutwin::canvas
{
    class Engine;
    class Entity;

    struct SceneSaveOptions
    {
        /// The entity whose children are saved; null for the engine's root.
        Entity* root = nullptr;
        /// Writes the scene's settings and environment.
        bool sceneSettings = true;
        /// Files are named relative to this directory (saveSceneFile: the file's); empty, as given.
        std::filesystem::path baseDirectory;
    };

    struct SceneLoadOptions
    {
        /// The entity the saved entities become children of; null for the engine's root.
        Entity* parent = nullptr;
        /// Applies the saved scene settings and environment.
        bool sceneSettings = true;
        /// Relative files are found from this directory (loadSceneFile: the file's).
        std::filesystem::path baseDirectory;
    };

    struct SceneLoadResult
    {
        bool ok = false;
        /// Why the document could not be read; the scene is unchanged then.
        std::string error;
        /// What could not be restored; the rest was.
        std::vector<std::string> warnings;
        /// The top-level entities created, in the saved order.
        std::vector<Entity*> entities;
        /// The scene holds its environment atlas by raw pointer: keep these while it uses it.
        std::vector<std::shared_ptr<const void>> sceneResources;
    };

    /// The children of the options' root as a JSON document; `warnings` (may be null) gets what was
    /// left out.
    std::string saveScene(Engine& engine, const SceneSaveOptions& options = {},
        std::vector<std::string>* warnings = nullptr);

    /// saveScene written to `file`, with files named relative to its directory unless the options
    /// name another. False when the file cannot be written.
    bool saveSceneFile(Engine& engine, const std::filesystem::path& file, SceneSaveOptions options = {},
        std::vector<std::string>* warnings = nullptr);

    /// The entities of a saveScene document created under the options' parent, and its scene
    /// settings applied. Entity references between saved entities are remapped to the new ones.
    SceneLoadResult loadScene(Engine& engine, std::string_view document, const SceneLoadOptions& options = {});

    /// loadScene of a file, with relative files found from its directory unless the options name
    /// another.
    SceneLoadResult loadSceneFile(Engine& engine, const std::filesystem::path& file, SceneLoadOptions options = {});
}

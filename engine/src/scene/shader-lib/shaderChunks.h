// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.07.2026
//
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "platform/graphics/graphicsDevice.h"

namespace visutwin::canvas
{
    /// Where the shader source tree (`engine/shaders/slang/...`) is looked for, in order:
    /// $VISUTWIN_ENGINE_SHADERS, the engine's source tree, the working directory and two
    /// parents, the installed data directory.
    std::vector<std::filesystem::path> shaderSourceRoots();

    /**
     * @brief Registry of the forward program's shader chunks, with user overrides.
     * @ingroup group_scene_shaderlib
     *
     * The defaults are the files under `engine/shaders/slang/forward`, keyed by stem. An
     * override (Slang) replaces that file wherever a program includes it, compiled at run
     * time; its hash keys the variant. One per ProgramLibrary; material overrides win.
     */
    class ShaderChunks
    {
    public:
        ShaderChunks();

        /// True when the default chunk sources were found on disk.
        bool loaded() const { return _defaults != nullptr; }

        /// Directory the default chunks were loaded from.
        const std::filesystem::path& rootPath() const;

        /// The override when present, else the default; null for unknown names.
        const std::string* get(const std::string& name) const;

        /// True when a default or override exists for the name.
        bool has(const std::string& name) const;

        /// Overriding moves hash(); variants recompile lazily under their new keys.
        void set(const std::string& name, std::string source);

        /// Restores the default; false when the name was not overridden.
        bool remove(const std::string& name);

        void clearOverrides();

        size_t overrideCount() const { return _overrides.size(); }
        const std::unordered_map<std::string, std::string>& overrides() const { return _overrides; }

        /// Fingerprint of the override set (0 when none), folded into variant keys.
        uint64_t hash() const { return _hash; }

        /// Names of all default chunks, sorted.
        std::vector<std::string> names() const;

        /// Shared with per-material override hashing.
        static uint64_t hashChunkMap(const std::unordered_map<std::string, std::string>& chunks);

    private:
        const std::unordered_map<std::string, std::string>* _defaults = nullptr;
        std::unordered_map<std::string, std::string> _overrides;
        uint64_t _hash = 0;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 08.11.2026
//
// Watches a shader source tree by polling .slang modification times (portable, and well under
// a millisecond for a few hundred files). Polled per frame under VISUTWIN_SHADER_WATCH.
//
#pragma once

#include <chrono>
#include <filesystem>
#include <map>

namespace visutwin::canvas
{
    class ShaderSourceWatcher
    {
    public:
        explicit ShaderSourceWatcher(std::filesystem::path directory,
            std::chrono::milliseconds interval = std::chrono::milliseconds(250));

        /// Whether a .slang file was added, removed or modified since the previous look; the first
        /// look answers false. Looks at most once per interval, otherwise answers false.
        bool poll();

        const std::filesystem::path& directory() const { return _directory; }

    private:
        using Snapshot = std::map<std::filesystem::path, std::filesystem::file_time_type>;
        Snapshot snapshot() const;

        std::filesystem::path _directory;
        std::chrono::milliseconds _interval;
        std::chrono::steady_clock::time_point _lastLook{};
        Snapshot _files;
        bool _looked = false;
    };
}

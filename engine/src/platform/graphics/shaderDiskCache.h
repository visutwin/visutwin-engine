// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.10.2026
//
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace visutwin::canvas
{
    /**
     * Compiled shader products kept on disk between runs, for a backend without a system cache:
     * Vulkan's run-time SPIR-V and its pipeline cache. An entry is found by a hash of its key and
     * accepted only when the stored key matches byte for byte, so a collision or stale file is a
     * miss, as is a short, damaged or other-version file.
     */
    class ShaderDiskCache
    {
    public:
        /// A cache that stores and finds nothing.
        ShaderDiskCache() = default;
        /// Created on the first store; an empty path disables it.
        explicit ShaderDiskCache(std::filesystem::path directory);

        [[nodiscard]] bool enabled() const { return !_directory.empty(); }
        [[nodiscard]] const std::filesystem::path& directory() const { return _directory; }

        /// The payload under (`kind`, `key`), or nothing. A hit on a file a day old refreshes its
        /// modification time, so prune() keeps what is still read.
        [[nodiscard]] std::optional<std::vector<uint8_t>> load(std::string_view kind, std::string_view key) const;

        /// The stored file's size, header included, so a caller can refuse an entry too large.
        [[nodiscard]] std::optional<uint64_t> storedSize(std::string_view kind, std::string_view key) const;

        /// Writes through a temporary file and a rename, so a reader never sees half of it.
        bool store(std::string_view kind, std::string_view key, std::span<const uint8_t> payload) const;

        /**
         * The cache directory: `configured`, or the per-user cache directory when empty.
         * VISUTWIN_SHADER_CACHE_DIR overrides it, VISUTWIN_SHADER_CACHE=0 disables caching.
         * Empty when off or no location is found.
         */
        static std::filesystem::path resolveDirectory(const std::string& configured, bool enabled);

        struct PruneLimits
        {
            /// An entry not modified (or read) for this long is removed.
            std::chrono::hours maxAge{24 * 14};
            /// Then the oldest go until the total fits.
            uint64_t maxTotalBytes{256ull << 20};
            /// A temporary this old belongs to a writer that died mid-store.
            std::chrono::minutes temporaryAge{60};
        };
        struct PruneResult
        {
            uint32_t filesRemoved = 0;
            uint64_t bytesRemoved = 0;
            uint64_t bytesKept = 0;
        };

        /**
         * Removes dead temporaries, entries past the age limit, then the oldest until the total
         * fits. Touches only files named as this cache names them.
         */
        PruneResult prune(const PruneLimits& limits) const;
        PruneResult prune() const { return prune(PruneLimits{}); }

        /// "" if unknown.
        static std::string executableName();

    private:
        [[nodiscard]] std::filesystem::path pathFor(std::string_view kind, std::string_view key) const;

        std::filesystem::path _directory;
    };
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// The Slang compiler behind the single-source shaders: one module to MSL / a metallib, SPIR-V or
// WGSL. Without the Slang library in the build every request fails with a diagnostic.
// Variants are `[[vk::constant_id(N)]] const uint vtFeatureMaskN`, and bindings carry both
// `register(...)` (Metal) and `[[vk::binding]]` (Vulkan, WGSL): AGENTS.md, single-source shaders.
//
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace visutwin::canvas
{
    enum class SlangTarget
    {
        Msl,       ///< Metal Shading Language source, every entry point in one library
        MetalLib,  ///< A compiled Metal library (Slang runs Apple's compiler)
        Spirv,     ///< SPIR-V, one module per entry point
        Wgsl,      ///< WebGPU Shading Language source
    };

    struct SlangCompileRequest
    {
        std::string moduleName;               ///< Names the module in diagnostics
        std::string source;                   ///< The module's Slang source
        std::vector<std::string> entryPoints; ///< `[shader(...)]` functions to compile, in order
        SlangTarget target = SlangTarget::Spirv;
        /// Preprocessor defines. VT_TARGET_METAL is added for the Metal targets.
        std::vector<std::pair<std::string, std::string>> defines;
        std::vector<std::string> searchPaths; ///< Where `import` / `#include` look
        /// Served from memory by file name, ahead of the search paths.
        std::vector<std::pair<std::string, std::string>> virtualFiles;
        bool debugInfo = false;
    };

    struct SlangCompileResult
    {
        bool ok = false;
        /// SPIR-V only: one blob per requested entry point, in request order.
        std::vector<std::vector<uint8_t>> entryPointCode;
        /// Msl / MetalLib / Wgsl: the whole program with every entry point.
        std::vector<uint8_t> programCode;
        /// Per requested entry: a compute entry's `[numthreads]`, zero for other stages.
        std::vector<std::array<uint32_t, 3>> entryPointThreadGroupSizes;
        std::string diagnostics;
        double seconds = 0.0; ///< Wall time of the compile

        [[nodiscard]] std::vector<uint32_t> spirv(size_t entryPoint) const;
        [[nodiscard]] std::string programText() const
        {
            return std::string(programCode.begin(), programCode.end());
        }
    };

    class SlangCompiler
    {
    public:
        /// True when the build links the Slang library.
        [[nodiscard]] static bool available();
        /// "unavailable" without the library. Part of cache keys.
        [[nodiscard]] static const char* version();

        /// Safe to call from several threads at once.
        [[nodiscard]] static SlangCompileResult compile(const SlangCompileRequest& request);

        /// Makes each `readOnly` buffer `const device` in Slang's MSL (Apple's compiler warns about
        /// writable resources in a vertex function). Twin of const_read_only_buffers in
        /// generate_slang_bundle.py: change both.
        [[nodiscard]] static std::string constReadOnlyBuffers(std::string msl, const std::vector<std::string>& readOnly);

        /// Puts each `dualSourceSecondary` output at [[color(0), index(1)]] in Slang's MSL. Twin of
        /// the bundle generator's dual_source_outputs: change both.
        [[nodiscard]] static std::string dualSourceOutputs(std::string msl);
    };
}

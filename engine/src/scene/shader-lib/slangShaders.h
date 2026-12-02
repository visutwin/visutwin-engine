// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// The single-source shader programs (engine/shaders/slang/programs), from the build's bundle
// or, under VISUTWIN_SLANG_RUNTIME (or for a program the bundle lacks), compiled from the
// source tree at run time.
//
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "platform/graphics/shaderFeatures.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Shader;
    struct ShaderCode;

    /// A descriptor's kind, as an entry's reflected layout names it.
    enum class SlangDescriptorKind : uint8_t
    {
        UniformBuffer,
        StorageBuffer,
        CombinedImageSampler,
        SampledImage,
        Sampler
    };

    /// One descriptor an entry point's SPIR-V uses, from the build's reflection.
    struct SlangReflectedBinding
    {
        std::string_view name;
        uint32_t set = 0;
        uint32_t binding = 0;
        SlangDescriptorKind kind = SlangDescriptorKind::UniformBuffer;
        uint32_t blockBytes = 0;   // a uniform block's size; 0 otherwise
    };

    /// A program the build compiled into the bundle, as the backends consume it.
    struct SlangBundledProgram
    {
        std::string_view name;
        std::string_view vertexEntry;    // empty when the program has no such stage
        std::string_view fragmentEntry;
        std::string_view computeEntry;
        std::string_view metalSource;    // MSL with every entry point; empty when Metal was not built
        const uint8_t* metalLibrary = nullptr;  // the same as a compiled metallib; null when not built
        size_t metalLibraryBytes = 0;
        const uint32_t* vertexSpirv = nullptr;
        size_t vertexSpirvWords = 0;
        const uint32_t* fragmentSpirv = nullptr;
        size_t fragmentSpirvWords = 0;
        const uint32_t* computeSpirv = nullptr;
        size_t computeSpirvWords = 0;

        /// Every entry point, in source order, with its SPIR-V when Vulkan was built.
        struct Entry
        {
            std::string_view stage;   // "vertex", "fragment" or "compute"
            std::string_view name;
            const uint32_t* spirv = nullptr;
            size_t spirvWords = 0;
            /// The layout Vulkan's descriptor contract is checked against; empty without SPIR-V.
            std::vector<SlangReflectedBinding> bindings;
            uint32_t pushConstantBytes = 0;
            std::array<uint32_t, 3> threadGroupSize{};
        };
        std::vector<Entry> entries;
    };

    /// A program's code for one device, every entry point included.
    struct SlangProgramBuild
    {
        struct Entry
        {
            std::string stage;
            std::string name;
            std::vector<uint32_t> spirv;   // Vulkan only
            /// A compute entry's `[numthreads]`; zero otherwise and for SPIR-V from the
            /// persistent cache (the module declares it).
            std::array<uint32_t, 3> threadGroupSize{};
        };
        std::string metalSource;           // Metal: MSL with every entry point
        std::vector<uint8_t> metalLibrary; // Metal: the same, compiled (the bundle's)
        std::vector<Entry> entries;
    };

    /// File overrides for a runtime compile: a file NAME and the source replacing it wherever
    /// it is included.
    using SlangFileOverrides = std::vector<std::pair<std::string, std::string>>;

    /// Whether every program compiles from the source tree (VISUTWIN_SLANG_RUNTIME or
    /// VISUTWIN_SHADER_WATCH).
    [[nodiscard]] bool slangRuntimeCompileWanted();

    /// Every entry point of `program` / `variant`: from the bundle, or compiled from the tree
    /// under the runtime path, a missing program or non-empty `overrides`. False, logged, on failure.
    [[nodiscard]] bool loadSlangProgram(GraphicsDevice* device, std::string_view program, std::string_view variant,
        const SlangFileOverrides& overrides, SlangProgramBuild& out);

    /// The bundle's entry for `program` / `variant`. A program without `// @variant` lines
    /// has the single variant "".
    [[nodiscard]] bool findBundledSlangProgram(std::string_view program, SlangBundledProgram& out,
        std::string_view variant = {});

    /// Compiles from the source tree; public so a test can drive the runtime path.
    [[nodiscard]] bool compileSlangProgramFromSource(GraphicsDevice* device, std::string_view program,
        ShaderCode& code, std::string_view variant = {});

    /// Whether a fragment stage's SPIR-V writes no output (a depth-only stage that may only
    /// discard), which a depth-only pass needs to keep it (ShaderCode::depthOnlyFragment).
    [[nodiscard]] bool spirvFragmentWritesNoOutput(const std::vector<uint32_t>& spirv);

    /// Cached on the device as "slang:<program>[@<variant>]" (plus the features' hash). Null,
    /// logged, when neither the bundle nor the tree has it.
    std::shared_ptr<Shader> getOrCreateSlangShader(GraphicsDevice* device, const std::string& program,
        const std::string& variant = {}, const ShaderFeatureSet& features = {});

    /// An application's Slang shader, written as an engine program, compiled at run time
    /// against the engine's modules and bindings (needs the source tree). The first entry of
    /// each stage is the shader's. Null, logged, when it does not compile.
    std::shared_ptr<Shader> getOrCreateSlangShaderFromSource(GraphicsDevice* device, const std::string& name,
        const std::string& source, const std::string& variant = {});

    /// `program` with some files replaced (by NAME, as a chunk override), compiled at run time.
    /// Null, logged, when it does not compile.
    std::shared_ptr<Shader> getOrCreateSlangShaderWithFiles(GraphicsDevice* device, const std::string& program,
        const SlangFileOverrides& files, const std::string& variant = {}, const ShaderFeatureSet& features = {});

    /// Whether VISUTWIN_SHADER_WATCH is set (and not "0"); implies the runtime path.
    [[nodiscard]] bool slangShaderWatchEnabled();

    [[nodiscard]] std::filesystem::path slangShaderSourceDir();

    /// Every source a compile reads: the program, its includes, every module and the bindings.
    /// 0 when the program is not found.
    [[nodiscard]] uint64_t slangSourceFingerprint(std::string_view program, std::string_view variant,
        const SlangFileOverrides& files = {});

    /// Recompiles every watched Slang shader whose sources moved and swaps the code into the
    /// existing Shader; a failed compile keeps the old code. Returns the number reloaded.
    int reloadChangedSlangShaders(GraphicsDevice* device);
}

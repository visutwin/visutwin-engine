// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.10.2025
//
#pragma once

#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <Metal/Metal.hpp>
#include <Foundation/NSBundle.hpp>

#include "platform/graphics/shader.h"

namespace visutwin::canvas
{
    /**
     * Metal shader. Its library starts compiling, asynchronously, when the shader is CREATED and
     * getLibrary() waits for it, so create every new shader a frame needs before using the first
     * (AGENTS.md, "A shader is CREATED before the frame's first pass draws"). Shaders with the
     * same source on one device share one compile.
     */
    class MetalShader : public Shader
    {
    public:
        MetalShader(GraphicsDevice* graphicsDevice, const ShaderDefinition& definition, std::string sourceCode = "");
        /// From a compiled Metal library (a metallib's bytes), loaded at once.
        MetalShader(GraphicsDevice* graphicsDevice, const ShaderDefinition& definition,
            const std::vector<uint8_t>& library);
        ~MetalShader() override;

        MTL::Library* getLibrary(MTL::Device* device, const NS::Bundle* bundle, NS::Error** error);

        /// The entry point `name` from `library`, with the feature words as function constants
        /// 0..N-1 under specializeFeatures(). Null (and `error` set) when missing.
        MTL::Function* newFunction(MTL::Library* library, const std::string& name, NS::Error** error) const;

        /// Off for a shader whose source carries its variant as preprocessor defines.
        void setSpecializeFeatures(const bool value) { _specializeFeatures = value; }
        [[nodiscard]] bool specializesFeatures() const { return _specializeFeatures; }

        bool waitUntilCompiled() override;

    protected:
        void swapBackendCode(Shader& other) override;

    private:
    public:
        // Shared with its completion handler, which may run after the shader is gone, and with
        // every shader of the same source.
        struct Compile
        {
            ~Compile();
            std::mutex mutex;
            std::condition_variable done;
            bool finished = false;
            MTL::Library* library = nullptr;   // retained, released with the compile
            std::string error;
            MTL::Device* device = nullptr;
            std::string source;                // what was compiled, compared on a lookup
        };

    private:

        MTL::CompileOptions* newCompileOptions() const;
        void reportCompileFailure(const std::string& reason) const;

        std::string _sourceCode;
        std::unordered_map<MTL::Device*, MTL::Library*> _libraries;
        // Guards the library map and the pending compile: getLibrary also runs on precompile threads.
        std::mutex _libraryMutex;
        std::shared_ptr<Compile> _compile;
        MTL::Device* _compileDevice = nullptr;
        bool _specializeFeatures = false;
    };
}

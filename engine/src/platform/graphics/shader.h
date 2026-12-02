// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 14.09.2025
//
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "platform/graphics/shaderFeatures.h"

namespace visutwin::canvas
{
    struct ShaderDefinition
    {
        std::string name;

        std::string vshader;  // Vertex shader entry-point name
        std::string fshader;  // Fragment shader entry-point name
        std::string cshader;  // Compute shader entry-point name (optional)
        // Resolved by ProgramLibrary: Vulkan specialization and Metal function constants.
        ShaderFeatureSet features;
    };

    /**
     * @brief Compiled shader code for GraphicsDevice::createShaderFromCode: MSL or a metallib for
     * Metal, SPIR-V per stage for Vulkan. With `specializeFeatures` the feature words are bound
     * as specialization / function constants, ids 0..kShaderFeatureWordCount-1.
     */
    struct ShaderCode
    {
        /// One entry point of a program compiled to SPIR-V on its own.
        struct SpirvEntry
        {
            std::string name;
            std::vector<uint32_t> words;
        };

        std::string metalSource;
        std::vector<uint8_t> metalLibrary;
        std::vector<uint32_t> vertexSpirv;
        std::vector<uint32_t> fragmentSpirv;
        std::vector<uint32_t> computeSpirv;
        /// Vulkan: the further vertex entries of a program picking its vertex stage per draw (the
        /// forward family); vertexSpirv is the plain one.
        std::vector<SpirvEntry> vertexFamily;
        /// The fragment stage writes no colour, or there is none: a depth-only pass may run it.
        bool depthOnlyFragment = false;
        bool specializeFeatures = true;
        /// `[numthreads]` from Slang's reflection (zero: unknown). Metal needs it; Vulkan reads
        /// the SPIR-V.
        std::array<uint32_t, 3> computeThreadGroupSize{};
    };

    class GraphicsDevice;

    /// A GPU program, created from a shader definition.
    class Shader
    {
    public:
        Shader(GraphicsDevice* graphicsDevice, const ShaderDefinition& definition);
        virtual ~Shader() = default;

        int id() const { return _id; }
        const std::string& vertexEntry() const { return _definition.vshader; }
        const std::string& fragmentEntry() const { return _definition.fshader; }
        const std::string& computeEntry() const { return _definition.cshader; }
        const std::string& name() const { return _definition.name; }
        const ShaderFeatureSet& features() const { return _definition.features; }
        const ShaderDefinition& definition() const { return _definition; }
        GraphicsDevice* graphicsDevice() const { return _device; }

        /// All zero when the shader does not declare one (a custom MSL kernel).
        const std::array<uint32_t, 3>& computeThreadGroupSize() const { return _computeThreadGroupSize; }
        bool hasComputeThreadGroupSize() const
        {
            return _computeThreadGroupSize[0] > 0 && _computeThreadGroupSize[1] > 0 && _computeThreadGroupSize[2] > 0;
        }
        void setComputeThreadGroupSize(const std::array<uint32_t, 3>& size) { _computeThreadGroupSize = size; }

        /// Takes `fresh`'s compiled code AND its id in place (shader hot reload): holders keep the
        /// object, and pipeline caches keyed on the id rebuild. False, with nothing changed, for
        /// another backend type.
        bool adoptCode(Shader& fresh);

        /// False when compilation failed. Metal compiles asynchronously from the constructor.
        virtual bool waitUntilCompiled() { return true; }

    protected:
        /// The backend's half of adoptCode: swap every member holding compiled code. A new
        /// backend shader class must override it, or a reload swaps nothing.
        virtual void swapBackendCode(Shader& /*other*/) {}

    private:
        void processDefinition();

        void processVertexFragmentShaders();

        void validatePlatformSupport() const;

        static int _nextId;

        // Co-owned counter, so a shader outliving its device still decrements live memory.
        class LiveCount
        {
        public:
            explicit LiveCount(std::shared_ptr<std::atomic<int>> counter) : _counter(std::move(counter)) { add(1); }
            LiveCount(const LiveCount& other) : LiveCount(other._counter) {}
            LiveCount& operator=(const LiveCount& other)
            {
                if (this != &other) {
                    add(-1);
                    _counter = other._counter;
                    add(1);
                }
                return *this;
            }
            ~LiveCount() { add(-1); }

        private:
            void add(const int delta) const
            {
                if (_counter) {
                    _counter->fetch_add(delta, std::memory_order_relaxed);
                }
            }
            std::shared_ptr<std::atomic<int>> _counter;
        };

        GraphicsDevice* _device;
        int _id;
        ShaderDefinition _definition;
        std::array<uint32_t, 3> _computeThreadGroupSize{};
        LiveCount _live;
    };

    std::shared_ptr<Shader> createShader(GraphicsDevice* graphicsDevice, const ShaderDefinition& definition,
        const std::string& sourceCode = "");
}

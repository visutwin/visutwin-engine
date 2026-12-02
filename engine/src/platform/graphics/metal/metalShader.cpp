// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.10.2025
//
#include "metalShader.h"

#include <cstdlib>
#include <fstream>
#include <utility>

#include <dispatch/dispatch.h>

#include "metalGraphicsDevice.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    MetalShader::Compile::~Compile()
    {
        if (library) {
            library->release();
        }
    }

    namespace
    {
        // Compiles by source hash, held weakly, for a shader of the same source to join.
        struct CompileTable
        {
            std::mutex mutex;
            std::unordered_map<uint64_t, std::vector<std::weak_ptr<MetalShader::Compile>>> compiles;
        };

        CompileTable& compileTable()
        {
            static CompileTable table;
            return table;
        }

        uint64_t sourceHash(const std::string& source)
        {
            uint64_t hash = 14695981039346656037ull;
            for (const unsigned char c : source) {
                hash = (hash ^ c) * 1099511628211ull;
            }
            return hash;
        }
    }

    MetalShader::MetalShader(GraphicsDevice* graphicsDevice, const ShaderDefinition& definition, std::string sourceCode)
        : Shader(graphicsDevice, definition), _sourceCode(std::move(sourceCode))
    {
        // Start compiling now. With no source or no Metal device, getLibrary compiles on demand.
        auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(graphicsDevice);
        MTL::Device* device = metalDevice ? metalDevice->raw() : nullptr;
        if (!device || _sourceCode.empty()) {
            return;
        }
        // VISUTWIN_METAL_DUMP_MSL=<dir> writes every compiled source to <dir>/<shader name>.metal.
        if (const char* dumpDir = std::getenv("VISUTWIN_METAL_DUMP_MSL"); dumpDir && dumpDir[0]) {
            std::string fileName = definition.name;
            for (char& c : fileName) {
                if (c == '/' || c == ':' || c == ' ') {
                    c = '_';
                }
            }
            if (std::ofstream out(std::string(dumpDir) + "/" + fileName + ".metal"); out) {
                out << _sourceCode;
            }
        }

        _compileDevice = device;

        const uint64_t hash = sourceHash(_sourceCode);
        {
            CompileTable& table = compileTable();
            const std::lock_guard lock(table.mutex);
            auto& bucket = table.compiles[hash];
            std::erase_if(bucket, [](const std::weak_ptr<Compile>& entry) { return entry.expired(); });
            for (const auto& entry : bucket) {
                if (auto compile = entry.lock(); compile && compile->device == device && compile->source == _sourceCode) {
                    _compile = std::move(compile);
                    return;
                }
            }
            _compile = std::make_shared<Compile>();
            _compile->device = device;
            _compile->source = _sourceCode;
            bucket.push_back(_compile);
        }

        auto* compileOptions = newCompileOptions();
        device->newLibrary(NS::String::string(_sourceCode.c_str(), NS::UTF8StringEncoding), compileOptions,
            [state = _compile](MTL::Library* library, NS::Error* error) {
                const std::lock_guard lock(state->mutex);
                if (library) {
                    library->retain();
                    state->library = library;
                } else {
                    state->error = (error && error->localizedDescription())
                        ? error->localizedDescription()->utf8String() : "unknown error";
                }
                state->finished = true;
                state->done.notify_all();
            });
        compileOptions->release();
    }

    MetalShader::MetalShader(GraphicsDevice* graphicsDevice, const ShaderDefinition& definition,
        const std::vector<uint8_t>& library)
        : Shader(graphicsDevice, definition)
    {
        auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(graphicsDevice);
        MTL::Device* device = metalDevice ? metalDevice->raw() : nullptr;
        if (!device || library.empty()) {
            return;
        }
        // dispatch_data_create copies the bytes.
        dispatch_data_t data = dispatch_data_create(library.data(), library.size(), nullptr,
            DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        NS::Error* error = nullptr;
        MTL::Library* loaded = device->newLibrary(data, &error);
        dispatch_release(data);
        if (loaded) {
            _libraries[device] = loaded;
        } else {
            reportCompileFailure(std::string("metallib rejected: ") +
                ((error && error->localizedDescription()) ? error->localizedDescription()->utf8String()
                                                           : "unknown error"));
        }
    }

    MetalShader::~MetalShader()
    {
        // The compile's last owner releases its library.
        _compile.reset();
        for (const auto& [_, library] : _libraries) {
            if (library) {
                library->release();
            }
        }
    }

    bool MetalShader::waitUntilCompiled()
    {
        auto* metalDevice = dynamic_cast<MetalGraphicsDevice*>(graphicsDevice());
        if (!metalDevice || !metalDevice->raw()) {
            return true;
        }
        NS::Error* error = nullptr;
        return getLibrary(metalDevice->raw(), nullptr, &error) != nullptr;
    }

    void MetalShader::swapBackendCode(Shader& other)
    {
        auto& fresh = static_cast<MetalShader&>(other);
        std::swap(_sourceCode, fresh._sourceCode);
        std::swap(_libraries, fresh._libraries);
        std::swap(_compile, fresh._compile);
        std::swap(_compileDevice, fresh._compileDevice);
        std::swap(_specializeFeatures, fresh._specializeFeatures);
    }

    MTL::Function* MetalShader::newFunction(MTL::Library* library, const std::string& name, NS::Error** error) const
    {
        if (!library) {
            return nullptr;
        }
        auto* functionName = NS::String::string(name.c_str(), NS::UTF8StringEncoding);
        if (!_specializeFeatures) {
            return library->newFunction(functionName);
        }
        // Constant i = feature word i, matching vtFeatureMask<N> and Vulkan's specialization map.
        auto* constants = MTL::FunctionConstantValues::alloc()->init();
        const auto& words = features().words();
        constants->setConstantValues(words.data(), MTL::DataTypeUInt,
            NS::Range::Make(0, static_cast<NS::UInteger>(words.size())));
        MTL::Function* function = library->newFunction(functionName, constants, error);
        constants->release();
        return function;
    }

    MTL::CompileOptions* MetalShader::newCompileOptions() const
    {
        auto* compileOptions = MTL::CompileOptions::alloc()->init();
        // RELAXED, as the bundle's metallibs, so a runtime compile is bit-identical to its bundled
        // twin (AGENTS.md, single-source shaders).
        compileOptions->setMathMode(MTL::MathModeRelaxed);
        return compileOptions;
    }

    void MetalShader::reportCompileFailure(const std::string& reason) const
    {
        spdlog::error("Metal shader compilation failed (VS={}, FS={}): {}",
            vertexEntry(), fragmentEntry(), reason);
    }

    MTL::Library* MetalShader::getLibrary(MTL::Device* device, const NS::Bundle* bundle, NS::Error** error)
    {
        (void)bundle;
        if (!device) {
            return nullptr;
        }
        const std::lock_guard libraryLock(_libraryMutex);

        const auto found = _libraries.find(device);
        if (found != _libraries.end()) {
            return found->second;
        }

        // Wait for the compile started at construction.
        if (_compile && device == _compileDevice) {
            MTL::Library* library = nullptr;
            std::string failure;
            {
                std::unique_lock lock(_compile->mutex);
                _compile->done.wait(lock, [this] { return _compile->finished; });
                // This shader's own reference; the compile keeps its own.
                library = _compile->library;
                if (library) {
                    library->retain();
                }
                failure = _compile->error;
            }
            _compile.reset();
            if (library) {
                _libraries[device] = library;
            } else {
                reportCompileFailure(failure.empty() ? "unknown error" : failure);
            }
            return library;
        }

        if (_sourceCode.empty()) {
            spdlog::error("MetalShader source is empty. Source-less metallib fallback was removed.");
            return nullptr;
        }

        auto* compileOptions = newCompileOptions();
        MTL::Library* library = device->newLibrary(NS::String::string(_sourceCode.c_str(), NS::UTF8StringEncoding),
            compileOptions, error);
        compileOptions->release();

        if (library) {
            _libraries[device] = library;
        } else {
            reportCompileFailure((error && *error)
                ? (*error)->localizedDescription()->utf8String()
                : "unknown error");
        }

        return library;
    }
}

// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.10.2025
//
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "platform/graphics/constants.h"
#include <thread>
#include <unordered_map>
#include <vector>

namespace visutwin::canvas
{
    class Engine;

    // ── Loaded data produced by background thread ──────────────────────────

    /**
     * What a ResourceHandler produces on the I/O thread. Textures arrive decoded; containers and
     * fonts as bytes (and GLBs pre-processed), the GPU work left to the main thread.
     */
    struct LoadedData
    {
        std::string url;

        /// Raw file bytes (container and font types).
        std::vector<uint8_t> bytes;

        /// Populated only by TextureResourceHandler.
        struct PixelData
        {
            std::vector<uint8_t>  pixels;      ///< LDR: RGBA8 interleaved.
            std::vector<float>    hdrPixels;   ///< HDR: RGBA32F interleaved.
            int  width    = 0;
            int  height   = 0;
            int  channels = 0;
            bool isHdr    = false;

            /// KTX2-transcoded: block data per mip level.
            bool isCompressed = false;
            uint32_t compressedFormat = 0;     ///< PixelFormat enum value.
            std::vector<std::vector<uint8_t>> compressedLevels;
        };

        std::optional<PixelData> pixelData;

        /// A GLB's shared_ptr<tinygltf::Model>.
        std::shared_ptr<void> preparsed;

        /// A GLB's shared_ptr<PreparedGlbData>: everything CPU-heavy done, only GPU creation left.
        std::shared_ptr<void> preparedData;
    };

    // ── Callback types ─────────────────────────────────────────────────────

    using LoadSuccessCallback = std::function<void(std::unique_ptr<LoadedData>)>;
    using LoadErrorCallback   = std::function<void(const std::string& error)>;

    // ── Resource handler base ──────────────────────────────────────────────

    /// Type-specific loading. `load()` runs on the I/O thread and must not touch the GPU device.
    class ResourceHandler
    {
    public:
        virtual ~ResourceHandler() = default;

        /// Load raw data from a local path; nullptr on failure.
        virtual std::unique_ptr<LoadedData> load(const std::string& url) = 0;
    };

    // ── Async resource loader ──────────────────────────────────────────────

    /**
     * @brief Async resource loader with background I/O thread, pixel decoding, and main-thread callbacks.
     * @ingroup group_framework_assets
     *
     * `load()` queues a request on the main thread; one worker thread runs the type's handler;
     * `processCompletions()` (from Engine::update) runs the callbacks on the main thread.
     */
    class ResourceLoader
    {
    public:
        explicit ResourceLoader(const std::shared_ptr<Engine>& engine);
        ~ResourceLoader();

        ResourceLoader(const ResourceLoader&) = delete;
        ResourceLoader& operator=(const ResourceLoader&) = delete;

        void addHandler(const std::string& type, std::unique_ptr<ResourceHandler> handler);

        void removeHandler(const std::string& type);

        /// Queue a load; the callback runs on the main thread in a later processCompletions().
        void load(const std::string& url, const std::string& type,
                  LoadSuccessCallback onSuccess, LoadErrorCallback onError = nullptr);

        /**
         * Runs completed callbacks; main thread only. `maxCompletions` 0 drains all; 1 spreads heavy
         * work (GLB parsing) across frames.
         */
        void processCompletions(int maxCompletions = 0);

        /** Stops the worker; idempotent. Undelivered completions are delivered as errors. */
        void shutdown();

        bool hasPending() const;

    private:
        void workerLoop();

        struct Request
        {
            std::string url;
            std::string type;
            LoadSuccessCallback onSuccess;
            LoadErrorCallback   onError;
        };

        struct Completion
        {
            std::unique_ptr<LoadedData> data;
            std::string                 error;
            LoadSuccessCallback         onSuccess;
            LoadErrorCallback           onError;
        };

        std::weak_ptr<Engine> _engine;

        // Main thread writes, worker reads: guarded by _handlersMutex. shared_ptr keeps a handler alive
        // across removeHandler() while a load runs.
        std::mutex _handlersMutex;
        std::unordered_map<std::string, std::shared_ptr<ResourceHandler>> _handlers;

        std::thread      _worker;
        std::atomic<bool> _running{false};

        // Main thread -> worker.
        std::mutex              _requestMutex;
        std::condition_variable _requestCV;
        std::deque<Request>     _requests;

        // Worker -> main thread.
        std::mutex          _completionMutex;
        std::deque<Completion> _completions;

        std::atomic<int> _pendingCount{0};
    };

    // ── Built-in resource handlers ─────────────────────────────────────────

    /** Decodes an image on the I/O thread; the main thread only creates and uploads the texture. */
    class TextureResourceHandler : public ResourceHandler
    {
    public:
        /// `ktx2TargetFormat`, the Basis/KTX2 transcode target, is chosen on the main thread from
        /// GraphicsDevice::preferredCompressedRgbaFormat(): load() runs on a worker. Never hard-code it.
        explicit TextureResourceHandler(PixelFormat ktx2TargetFormat)
            : _ktx2TargetFormat(ktx2TargetFormat) {}

        std::unique_ptr<LoadedData> load(const std::string& url) override;

    private:
        PixelFormat _ktx2TargetFormat;
    };

    /** Reads bytes; GLBs are also pre-processed on the I/O thread. OBJ/STL parse on the main thread. */
    class ContainerResourceHandler : public ResourceHandler
    {
    public:
        /// See TextureResourceHandler: the KHR_texture_basisu target comes from the main thread.
        explicit ContainerResourceHandler(PixelFormat ktx2TargetFormat)
            : _ktx2TargetFormat(ktx2TargetFormat) {}

        std::unique_ptr<LoadedData> load(const std::string& url) override;

    private:
        PixelFormat _ktx2TargetFormat;
    };

    class FontResourceHandler : public ResourceHandler
    {
    public:
        std::unique_ptr<LoadedData> load(const std::string& url) override;
    };
}

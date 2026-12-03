// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2025
//
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <variant>
#include <core/eventHandler.h>
#include <framework/handlers/containerResource.h>
#include <framework/handlers/fontResource.h>
#include <platform/graphics/texture.h>

namespace visutwin::canvas
{
    class GraphicsDevice;
    class ResourceLoader;

    namespace AssetType {
        constexpr const char* ANIMATION = "animation";
        constexpr const char* AUDIO = "audio";
        constexpr const char* BINARY = "binary";
        constexpr const char* CONTAINER = "container";
        constexpr const char* CUBEMAP = "cubemap";
        constexpr const char* CSS = "css";
        constexpr const char* FONT = "font";
        constexpr const char* GSPLAT = "gsplat";
        constexpr const char* JSON = "json";
        constexpr const char* HTML = "html";
        constexpr const char* MATERIAL = "material";
        constexpr const char* MODEL = "model";
        constexpr const char* RENDER = "render";
        constexpr const char* SCRIPT = "script";
        constexpr const char* SHADER = "shader";
        constexpr const char* SPRITE = "sprite";
        constexpr const char* TEMPLATE = "template";
        constexpr const char* TEXT = "text";
        constexpr const char* TEXTURE = "texture";
        constexpr const char* TEXTUREATLAS = "textureatlas";
    }

    namespace TextureType
    {
        constexpr const char* TEXTURETYPE_DEFAULT = "default";
        constexpr const char* TEXTURETYPE_RGBM = "rgbm";
        constexpr const char* TEXTURETYPE_RGBE = "rgbe";
        constexpr const char* TEXTURETYPE_RGBP = "rgbp";
        constexpr const char* TEXTURETYPE_SWIZZLEGGGR = "swizzleGGGR";
    }

    struct AssetData
    {
        std::string type = TextureType::TEXTURETYPE_DEFAULT;
        /// A distant texture aliases without mips. An environment atlas must say false: its rects are
        /// sampled at explicit levels.
        bool mipmaps = true;
        /// sRGB colour (Texture::srgb): its mips average in linear light.
        bool srgb = false;
        /// AssetType::CUBEMAP: six face files in the order +X, -X, +Y, -Y, +Z, -Z; `file` is not read.
        /// DEVIATION: faces are files, not texture assets, and there is no prefiltered .dds form.
        std::array<std::string, 6> faces;
    };

    // Borrowed: valid until the Asset is unloaded or destroyed.
    using Resource = std::variant<Texture*, ContainerResource*, FontResource*>;

    /**
     * @brief Loadable resource wrapper supporting textures, containers (GLB), and fonts.
     * @ingroup group_framework_assets
     */
    class Asset : public EventHandler
    {
    public:
        Asset(const std::string& name, const std::string& type, const std::string& file, const AssetData& data = {});
        ~Asset() override;

        Asset(const Asset&) = delete;
        Asset& operator=(const Asset&) = delete;
        Asset(Asset&&) = delete;
        Asset& operator=(Asset&&) = delete;

        static void setDefaultGraphicsDevice(const std::shared_ptr<GraphicsDevice>& graphicsDevice);

        bool preload() const { return _preload; }
        void setPreload(bool preload) { _preload = preload; }
        bool loaded() const { return !_resources.empty(); }
        bool loading() const { return _loading; }

        const std::string& name() const { return _name; }
        const std::string& type() const { return _type; }
        const std::string& file() const { return _file; }
        const AssetData& data() const { return _data; }

        void unload();

        /// Synchronous load. The Resource is BORROWED, but an entity instantiated from a container
        /// survives the asset's unload (AGENTS.md); a Texture* from a TEXTURE asset set on a material
        /// by hand does not.
        std::optional<Resource> resource();

        /// The resource as a T, loaded as resource() does; null when the load failed or the type differs.
        template <class T>
        T* resourceAs()
        {
            const auto loadedResource = resource();
            if (!loadedResource) {
                return nullptr;
            }
            T* const* typed = std::get_if<T*>(&*loadedResource);
            return typed ? *typed : nullptr;
        }

        /**
         * Loads on the ResourceLoader's thread and calls @p callback on the main thread in
         * processCompletions; at once if already loaded. Calls during a load coalesce onto it, and
         * destroying the Asset mid-load is safe (the completion becomes a no-op).
         */
        void loadAsync(ResourceLoader& loader,
                       std::function<void(std::optional<Resource>)> callback);

    private:
        using OwnedResource = std::variant<
            std::unique_ptr<Texture>,
            std::unique_ptr<ContainerResource>,
            std::unique_ptr<FontResource>>;

        static Resource observe(const OwnedResource& resource);

        // Tells a texture or container which file it came from, for a saved scene.
        void markSource(const Resource& resource) const;

        // The closure already pushed the resource; this clears _loading and fires the callbacks.
        void finishLoad(const std::optional<Resource>& result);

        static std::weak_ptr<GraphicsDevice> _defaultGraphicsDevice;

        bool _preload = false;

        std::string _name;
        std::string _type;
        std::string _file;

        AssetData _data;

        std::vector<OwnedResource> _resources;

        bool _loading = false;
        uint64_t _loadGeneration = 0;
        std::vector<std::function<void(std::optional<Resource>)>> _pendingCallbacks;

        // Dies with the Asset; the async completion's weak lock tests it.
        std::shared_ptr<bool> _aliveToken = std::make_shared<bool>(true);
    };
}

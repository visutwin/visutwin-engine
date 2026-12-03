// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
#include "sceneFile.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "framework/assets/asset.h"
#include "framework/batching/batchSplit.h"
#include "framework/components/decal/decalComponent.h"
#include "framework/components/render/primitiveGeometry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/script/scriptComponent.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "framework/handlers/containerResource.h"
#include "framework/properties/propertyTable.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/indexBuffer.h"
#include "platform/graphics/texture.h"
#include "platform/graphics/vertexBuffer.h"
#include "scene/materials/standardMaterial.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/scene.h"

namespace visutwin::canvas
{
    namespace
    {
        using Json = nlohmann::ordered_json;

        constexpr const char* kFormat = "visutwin-scene";
        constexpr int kVersion = 1;
        // The packed vertex: position, normal, uv0, tangent, uv1.
        constexpr size_t kPackedFloats = 14;

        struct MapSlot
        {
            const char* name;
            Texture* (StandardMaterial::*get)() const;
            void (StandardMaterial::*set)(Texture*);
        };

        const std::array<MapSlot, 7> kMaterialMaps = {{
            {"diffuseMap", &StandardMaterial::diffuseMap, &StandardMaterial::setDiffuseMap},
            {"normalMap", &StandardMaterial::normalMap, &StandardMaterial::setNormalMap},
            {"emissiveMap", &StandardMaterial::emissiveMap, &StandardMaterial::setEmissiveMap},
            {"metalnessMap", &StandardMaterial::metalnessMap, &StandardMaterial::setMetalnessMap},
            {"glossMap", &StandardMaterial::glossMap, &StandardMaterial::setGlossMap},
            {"opacityMap", &StandardMaterial::opacityMap, &StandardMaterial::setOpacityMap},
            {"aoMap", &StandardMaterial::aoMap, &StandardMaterial::setAoMap},
        }};

        constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        std::string base64Encode(const uint8_t* data, const size_t size)
        {
            std::string out;
            out.reserve((size + 2) / 3 * 4);
            for (size_t i = 0; i < size; i += 3) {
                const uint32_t b0 = data[i];
                const uint32_t b1 = i + 1 < size ? data[i + 1] : 0u;
                const uint32_t b2 = i + 2 < size ? data[i + 2] : 0u;
                const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
                out += kBase64[(triple >> 18) & 63u];
                out += kBase64[(triple >> 12) & 63u];
                out += i + 1 < size ? kBase64[(triple >> 6) & 63u] : '=';
                out += i + 2 < size ? kBase64[triple & 63u] : '=';
            }
            return out;
        }

        bool base64Decode(const std::string_view text, std::vector<uint8_t>& out)
        {
            if (text.size() % 4 != 0) {
                return false;
            }
            std::array<int, 256> lookup{};
            lookup.fill(-1);
            for (int i = 0; i < 64; ++i) {
                lookup[static_cast<uint8_t>(kBase64[i])] = i;
            }
            out.clear();
            out.reserve(text.size() / 4 * 3);
            for (size_t i = 0; i < text.size(); i += 4) {
                uint32_t triple = 0;
                int padding = 0;
                for (size_t k = 0; k < 4; ++k) {
                    const char c = text[i + k];
                    int value = 0;
                    if (c == '=') {
                        // Padding only at the end of the last quad.
                        if (i + 4 != text.size() || k < 2) {
                            return false;
                        }
                        ++padding;
                    } else {
                        if (padding > 0) {
                            return false;
                        }
                        value = lookup[static_cast<uint8_t>(c)];
                        if (value < 0) {
                            return false;
                        }
                    }
                    triple = (triple << 6) | static_cast<uint32_t>(value);
                }
                out.push_back(static_cast<uint8_t>(triple >> 16));
                if (padding < 2) {
                    out.push_back(static_cast<uint8_t>(triple >> 8));
                }
                if (padding < 1) {
                    out.push_back(static_cast<uint8_t>(triple));
                }
            }
            return true;
        }

        const char* encodingName(const TextureEncoding encoding)
        {
            switch (encoding) {
            case TextureEncoding::RGBP: return TextureType::TEXTURETYPE_RGBP;
            case TextureEncoding::RGBM: return TextureType::TEXTURETYPE_RGBM;
            case TextureEncoding::SwizzleGGGR: return TextureType::TEXTURETYPE_SWIZZLEGGGR;
            case TextureEncoding::Default: break;
            }
            return TextureType::TEXTURETYPE_DEFAULT;
        }

        std::string describe(const Entity& entity)
        {
            const std::string path = entity.path();
            return path.empty() ? "'" + entity.name() + "'" : "'" + path + "'";
        }

        // The writable properties as text, in the type's order.
        std::vector<std::pair<std::string, std::string>> formattedProperties(const TypeDesc& type, const void* target)
        {
            std::vector<std::pair<std::string, std::string>> out;
            for (const PropertyDesc& property : type.properties) {
                if (!property.readOnly()) {
                    out.emplace_back(property.name, formatPropertyValue(property, PropertyRegistry::get(property, target)));
                }
            }
            return out;
        }

        std::map<std::string, std::string> propertyMap(const TypeDesc& type, const void* target)
        {
            const auto values = formattedProperties(type, target);
            return {values.begin(), values.end()};
        }

        // ---- Saving ------------------------------------------------------------------------

        class SceneWriter
        {
        public:
            SceneWriter(Engine& engine, const SceneSaveOptions& options, std::vector<std::string>* warnings)
                : _engine(engine), _options(options), _warnings(warnings),
                  _registry(PropertyRegistry::instance())
            {
                if (const auto& device = engine.graphicsDevice()) {
                    _defaultMaterial = getDefaultMaterial(device).get();
                }
            }

            Json write()
            {
                Json entities = Json::array();
                Entity* root = _options.root ? _options.root : _engine.root();
                if (root) {
                    for (const auto& child : root->children()) {
                        if (auto* entity = dynamic_cast<Entity*>(child.get()); entity && !entity->excludedFromClone()) {
                            entities.push_back(writeEntity(*entity, false));
                        }
                    }
                }

                Json document;
                document["format"] = kFormat;
                document["version"] = kVersion;
                Json sceneJson;
                if (_options.sceneSettings && _engine.scene()) {
                    sceneJson = writeScene(*_engine.scene());
                }
                // The tables last: the entities and the scene fill them.
                document["textures"] = std::move(_textures);
                document["materials"] = std::move(_materials);
                document["meshes"] = std::move(_meshes);
                if (!sceneJson.is_null()) {
                    document["scene"] = std::move(sceneJson);
                }
                document["entities"] = std::move(entities);
                return document;
            }

        private:
            void warn(std::string message)
            {
                spdlog::warn("Scene save: {}", message);
                if (_warnings) {
                    _warnings->push_back(std::move(message));
                }
            }

            std::string fileName(const std::string& file) const
            {
                if (_options.baseDirectory.empty()) {
                    return file;
                }
                std::error_code error;
                const auto absolute = std::filesystem::absolute(file, error).lexically_normal();
                const auto base = std::filesystem::absolute(_options.baseDirectory, error).lexically_normal();
                // Relative only when the two share a directory below the root: a scene in /tmp names
                // a project's images by their absolute path, not by climbing to the root.
                auto a = absolute.begin();
                auto b = base.begin();
                int shared = 0;
                for (; a != absolute.end() && b != base.end() && *a == *b; ++a, ++b) {
                    ++shared;
                }
                const auto relative = absolute.lexically_relative(base);
                return relative.empty() || shared < 2 ? absolute.generic_string() : relative.generic_string();
            }

            // The texture's index in the table, or -1 for one that has no file.
            int texture(Texture* texture, const std::string& user, const bool quiet)
            {
                if (!texture) {
                    return -1;
                }
                if (const auto it = _textureIndex.find(texture); it != _textureIndex.end()) {
                    return it->second;
                }
                if (texture->sourceFile().empty()) {
                    if (!quiet) {
                        warn(user + ": the texture '" + texture->name() + "' was not loaded from a file; left out");
                    }
                    return -1;
                }
                Json entry;
                entry["file"] = fileName(texture->sourceFile());
                entry["encoding"] = encodingName(texture->encoding());
                entry["srgb"] = texture->srgb();
                entry["mipmaps"] = texture->mipmaps();
                entry["addressU"] = static_cast<int>(texture->addressU());
                entry["addressV"] = static_cast<int>(texture->addressV());
                entry["minFilter"] = static_cast<int>(texture->minFilter());
                entry["magFilter"] = static_cast<int>(texture->magFilter());
                const int index = static_cast<int>(_textures.size());
                _textures.push_back(std::move(entry));
                _textureIndex[texture] = index;
                return index;
            }

            // The material's index, or -1 for none (the default) or one no table describes.
            // `fromModel`: a model's material, whose images the model brings back itself.
            int material(Material* material, const std::string& user, const bool fromModel)
            {
                if (!material || material == _defaultMaterial) {
                    return -1;
                }
                if (const auto it = _materialIndex.find(material); it != _materialIndex.end()) {
                    return it->second;
                }
                auto* standard = dynamic_cast<StandardMaterial*>(material);
                const TypeDesc* type = _registry.type("standard");
                if (!standard || !type) {
                    warn(user + ": material '" + material->name() + "' is not a standard material; left out");
                    return -1;
                }
                Json properties = Json::object();
                for (const auto& [name, text] : formattedProperties(*type, standard)) {
                    properties[name] = text;
                }
                Json maps = Json::object();
                for (const MapSlot& slot : kMaterialMaps) {
                    if (Texture* map = (standard->*slot.get)()) {
                        if (const int index = texture(map, user + " " + slot.name, fromModel); index >= 0) {
                            maps[slot.name] = index;
                        }
                    }
                }
                Json entry;
                entry["name"] = material->name();
                entry["properties"] = std::move(properties);
                if (!maps.empty()) {
                    entry["maps"] = std::move(maps);
                }
                const int index = static_cast<int>(_materials.size());
                _materials.push_back(std::move(entry));
                _materialIndex[material] = index;
                return index;
            }

            // The mesh embedded in the table, or -1 for one that cannot be: only the packed vertex
            // layout of a triangle list, with its CPU copy, is written.
            int mesh(const MeshInstance& meshInstance, const std::string& user)
            {
                Mesh* mesh = meshInstance.mesh();
                if (!mesh) {
                    return -1;
                }
                if (const auto it = _meshIndex.find(mesh); it != _meshIndex.end()) {
                    return it->second;
                }
                if (meshInstance.skinInstance() || meshInstance.morphInstance() || meshInstance.instancingCount() > 0) {
                    warn(user + ": a skinned, morphed or instanced mesh cannot be saved; left out");
                    return -1;
                }
                const auto vertexBuffer = mesh->getVertexBuffer();
                const auto indexBuffer = mesh->getIndexBuffer();
                const Primitive primitive = mesh->getPrimitive();
                if (!vertexBuffer || !vertexBuffer->format() || !formatIsPackedVertexLayout(*vertexBuffer->format()) ||
                    vertexBuffer->storage().size() !=
                        static_cast<size_t>(vertexBuffer->numVertices()) * kPackedFloats * sizeof(float) ||
                    primitive.type != PrimitiveType::PRIMITIVE_TRIANGLES) {
                    warn(user + ": a mesh not in the packed triangle layout cannot be saved; left out");
                    return -1;
                }
                std::vector<uint32_t> indices;
                if (primitive.indexed && indexBuffer) {
                    const auto& bytes = indexBuffer->storage();
                    const int size = indexFormatBytes(indexBuffer->format());
                    const size_t available = bytes.size() / static_cast<size_t>(size);
                    const size_t first = static_cast<size_t>(std::max(primitive.base, 0));
                    const size_t count = static_cast<size_t>(std::max(primitive.count, 0));
                    if (first + count > available) {
                        warn(user + ": the mesh's index range is past its CPU copy; left out");
                        return -1;
                    }
                    indices.reserve(count);
                    for (size_t i = first; i < first + count; ++i) {
                        uint32_t value = 0;
                        if (size == 1) {
                            value = bytes[i];
                        } else if (size == 2) {
                            uint16_t v16 = 0;
                            std::memcpy(&v16, bytes.data() + i * 2, 2);
                            value = v16;
                        } else {
                            std::memcpy(&value, bytes.data() + i * 4, 4);
                        }
                        indices.push_back(value + static_cast<uint32_t>(primitive.baseVertex));
                    }
                } else {
                    const size_t first = static_cast<size_t>(std::max(primitive.base, 0));
                    for (size_t i = 0; i < static_cast<size_t>(std::max(primitive.count, 0)); ++i) {
                        indices.push_back(static_cast<uint32_t>(first + i));
                    }
                }
                const auto& vertices = vertexBuffer->storage();
                Json entry;
                entry["vertexCount"] = vertexBuffer->numVertices();
                entry["vertices"] = base64Encode(vertices.data(), vertices.size());
                entry["indices"] = base64Encode(reinterpret_cast<const uint8_t*>(indices.data()),
                    indices.size() * sizeof(uint32_t));
                const int index = static_cast<int>(_meshes.size());
                _meshes.push_back(std::move(entry));
                _meshIndex[mesh] = index;
                return index;
            }

            // A fresh object's values of a type, for writing only what differs; null when the type
            // cannot be made on its own. Every component type is added to ONE scratch entity, in the
            // table's order, so a type that needs another (the camera controls need a camera) has it.
            const std::map<std::string, std::string>* defaultsOf(const TypeDesc& type)
            {
                if (!_defaultsBuilt) {
                    _defaultsBuilt = true;
                    auto scratch = std::make_unique<Entity>();
                    scratch->setEngine(&_engine);
                    for (const auto& candidate : _registry.types()) {
                        if (candidate->name == "node") {
                            _defaults[candidate->name] = propertyMap(*candidate, scratch.get());
                        } else if (candidate->isComponent() && candidate->addTo(*scratch)) {
                            if (const void* target = candidate->resolve(*scratch)) {
                                _defaults[candidate->name] = propertyMap(*candidate, target);
                            }
                        }
                    }
                    scratch->destroy();
                }
                const auto it = _defaults.find(type.name);
                return it != _defaults.end() ? &it->second : nullptr;
            }

            // Whether every component of the entity is described by a type of the table.
            void checkComponents(Entity& entity, const std::vector<const void*>& resolved)
            {
                for (const auto& [typeId, component] : entity.components()) {
                    if (!component) {
                        continue;
                    }
                    if (auto* scripts = dynamic_cast<ScriptComponent*>(component)) {
                        const TypeDesc* controls = _registry.type("cameraControls");
                        const bool onlyControls = controls && controls->resolve(entity) && scripts->scriptCount() == 1;
                        if (!onlyControls && scripts->scriptCount() > 0) {
                            warn(describe(entity) + ": scripts other than the camera controls are not saved");
                        }
                        continue;
                    }
                    if (std::find(resolved.begin(), resolved.end(), component) == resolved.end()) {
                        warn(describe(entity) + ": a component the property table does not describe is not saved");
                    }
                }
            }

            Json writeEntity(Entity& entity, const bool insideModel)
            {
                const std::string user = describe(entity);
                // A model's own entity under the model it came from: found by name on load. One
                // outside its model (a clone of a part, a part moved away) is written whole.
                const bool modelRoot = !entity.sourceAsset().empty();
                const bool fromModel = modelRoot || (insideModel && entity.fromAsset());

                Json json;
                json["id"] = entity.id().value;
                if (modelRoot) {
                    json["asset"] = fileName(entity.sourceAsset());
                } else if (fromModel) {
                    json["fromAsset"] = true;
                }

                Json properties = Json::object();
                Json components = Json::array();
                std::vector<const void*> resolved;
                for (const auto& type : _registry.types()) {
                    if (!type->resolve) {
                        continue;
                    }
                    const void* target = type->resolve(entity);
                    if (!target) {
                        continue;
                    }
                    resolved.push_back(target);
                    if (type->isComponent()) {
                        components.push_back(type->name);
                    }
                    // A model's entity writes everything: what it is reset to is the model's value,
                    // not a fresh component's.
                    const std::map<std::string, std::string>* defaults = fromModel ? nullptr : defaultsOf(*type);
                    for (const auto& [name, text] : formattedProperties(*type, target)) {
                        if (defaults) {
                            if (const auto it = defaults->find(name); it != defaults->end() && it->second == text) {
                                continue;
                            }
                        }
                        properties[type->name + "." + name] = text;
                    }
                }
                checkComponents(entity, resolved);
                json["properties"] = std::move(properties);
                if (!components.empty()) {
                    json["components"] = std::move(components);
                }

                if (auto* render = entity.findComponent<RenderComponent>()) {
                    writeRender(*render, json, fromModel, user);
                }
                if (auto* decal = entity.findComponent<DecalComponent>()) {
                    Json images = Json::object();
                    if (const int index = texture(decal->texture(), user + " decal image", false); index >= 0) {
                        images["image"] = index;
                    }
                    if (const int index = texture(decal->normalMap(), user + " decal normal map", false); index >= 0) {
                        images["normalMap"] = index;
                    }
                    if (!images.empty()) {
                        json["decal"] = std::move(images);
                    }
                }

                Json children = Json::array();
                for (const auto& child : entity.children()) {
                    if (auto* childEntity = dynamic_cast<Entity*>(child.get());
                        childEntity && !childEntity->excludedFromClone()) {
                        children.push_back(writeEntity(*childEntity, fromModel));
                    }
                }
                if (!children.empty()) {
                    json["children"] = std::move(children);
                }
                return json;
            }

            void writeRender(RenderComponent& render, Json& json, const bool fromModel, const std::string& user)
            {
                Json materials = Json::array();
                bool anyMaterial = false;
                if (fromModel) {
                    // The model brings its meshes back; its materials take the edits.
                    for (MeshInstance* meshInstance : render.meshInstances()) {
                        const int index = meshInstance ? material(meshInstance->material(), user, true) : -1;
                        anyMaterial = anyMaterial || index >= 0;
                        materials.push_back(index);
                    }
                } else if (render.type() == "asset") {
                    Json meshes = Json::array();
                    for (MeshInstance* meshInstance : render.meshInstances()) {
                        if (!meshInstance) {
                            continue;
                        }
                        const int meshIndex = mesh(*meshInstance, user);
                        if (meshIndex < 0) {
                            continue;
                        }
                        const int materialIndex = material(meshInstance->material(), user, false);
                        anyMaterial = anyMaterial || materialIndex >= 0;
                        meshes.push_back(meshIndex);
                        materials.push_back(materialIndex);
                    }
                    if (!meshes.empty()) {
                        json["meshes"] = std::move(meshes);
                    }
                } else if (!render.meshInstances().empty() && render.meshInstances().front()) {
                    // A primitive: one material for all its parts.
                    const int index = material(render.meshInstances().front()->material(), user, false);
                    anyMaterial = index >= 0;
                    materials.push_back(index);
                }
                if (anyMaterial) {
                    json["materials"] = std::move(materials);
                }
            }

            Json writeScene(Scene& scene)
            {
                Json json;
                Json properties = Json::object();
                if (const TypeDesc* type = _registry.type("scene")) {
                    for (const auto& [name, text] : formattedProperties(*type, &scene)) {
                        properties[name] = text;
                    }
                }
                json["properties"] = std::move(properties);
                if (Texture* atlas = scene.envAtlas()) {
                    if (const int index = texture(atlas, "the scene's environment atlas", false); index >= 0) {
                        json["envAtlas"] = index;
                    }
                }
                return json;
            }

            Engine& _engine;
            const SceneSaveOptions& _options;
            std::vector<std::string>* _warnings;
            const PropertyRegistry& _registry;
            Material* _defaultMaterial = nullptr;

            Json _textures = Json::array();
            Json _materials = Json::array();
            Json _meshes = Json::array();
            std::unordered_map<const Texture*, int> _textureIndex;
            std::unordered_map<const Material*, int> _materialIndex;
            std::unordered_map<const Mesh*, int> _meshIndex;
            std::unordered_map<std::string, std::map<std::string, std::string>> _defaults;
            bool _defaultsBuilt = false;
        };

        // ---- Loading -----------------------------------------------------------------------

        struct LoadedTexture
        {
            Texture* texture = nullptr;
            std::shared_ptr<const void> owner;
        };

        class SceneReader
        {
        public:
            SceneReader(Engine& engine, const Json& document, const SceneLoadOptions& options, SceneLoadResult& result)
                : _engine(engine), _document(document), _options(options), _result(result),
                  _registry(PropertyRegistry::instance())
            {
                _textures.resize(arrayOf("textures").size());
                _materials.resize(arrayOf("materials").size());
                _meshes.resize(arrayOf("meshes").size());
                if (const auto& device = engine.graphicsDevice()) {
                    _defaultMaterial = getDefaultMaterial(device);
                }
            }

            void read()
            {
                Entity* parent = _options.parent ? _options.parent : _engine.root();
                for (const Json& entityJson : arrayOf("entities")) {
                    if (Entity* entity = readEntity(entityJson, *parent, nullptr)) {
                        _result.entities.push_back(entity);
                    }
                }
                resolveReferences();
                if (_options.sceneSettings && _document.contains("scene") && _engine.scene()) {
                    readScene(_document["scene"], *_engine.scene());
                }
            }

        private:
            const Json& arrayOf(const char* key) const
            {
                static const Json empty = Json::array();
                const auto it = _document.find(key);
                return it != _document.end() && it->is_array() ? *it : empty;
            }

            void warn(std::string message)
            {
                spdlog::warn("Scene load: {}", message);
                _result.warnings.push_back(std::move(message));
            }

            std::filesystem::path resolve(const std::string& file) const
            {
                std::filesystem::path path(file);
                if (path.is_relative() && !_options.baseDirectory.empty()) {
                    path = _options.baseDirectory / path;
                }
                return path.lexically_normal();
            }

            LoadedTexture texture(const Json& indexJson)
            {
                if (!indexJson.is_number_integer()) {
                    return {};
                }
                const int index = indexJson.get<int>();
                if (index < 0 || index >= static_cast<int>(_textures.size())) {
                    warn("texture " + std::to_string(index) + " is not in the table");
                    return {};
                }
                auto& slot = _textures[static_cast<size_t>(index)];
                if (slot) {
                    return *slot;
                }
                slot = LoadedTexture{};
                const Json& entry = arrayOf("textures")[static_cast<size_t>(index)];
                const std::string file = entry.value("file", "");
                const std::filesystem::path path = resolve(file);
                std::error_code error;
                if (file.empty() || !std::filesystem::is_regular_file(path, error)) {
                    warn("no image file '" + path.string() + "'");
                    return *slot;
                }
                AssetData data;
                data.type = entry.value("encoding", std::string(TextureType::TEXTURETYPE_DEFAULT));
                data.mipmaps = entry.value("mipmaps", true);
                data.srgb = entry.value("srgb", false);
                auto asset = std::make_shared<Asset>(path.filename().string(), AssetType::TEXTURE, path.string(), data);
                Texture* texture = asset->resourceAs<Texture>();
                if (!texture) {
                    warn("the image '" + path.string() + "' could not be read");
                    return *slot;
                }
                texture->setAddressU(static_cast<AddressMode>(entry.value("addressU", static_cast<int>(texture->addressU()))));
                texture->setAddressV(static_cast<AddressMode>(entry.value("addressV", static_cast<int>(texture->addressV()))));
                texture->setMinFilter(static_cast<FilterMode>(entry.value("minFilter", static_cast<int>(texture->minFilter()))));
                texture->setMagFilter(static_cast<FilterMode>(entry.value("magFilter", static_cast<int>(texture->magFilter()))));
                slot = LoadedTexture{texture, std::move(asset)};
                return *slot;
            }

            // Sets a standard material's saved properties and maps.
            void applyMaterial(const int index, StandardMaterial& material)
            {
                const Json& entry = arrayOf("materials")[static_cast<size_t>(index)];
                if (const TypeDesc* type = _registry.type("standard"); type && entry.contains("properties")) {
                    applyProperties(*type, &material, entry["properties"], "material " + std::to_string(index), "");
                }
                if (const auto maps = entry.find("maps"); maps != entry.end() && maps->is_object()) {
                    for (const MapSlot& slot : kMaterialMaps) {
                        if (const auto it = maps->find(slot.name); it != maps->end()) {
                            const LoadedTexture loaded = texture(*it);
                            if (loaded.texture) {
                                (material.*slot.set)(loaded.texture);
                                material.retainResource(loaded.owner);
                            }
                        }
                    }
                }
            }

            // A material of the table as a new material, shared by everything that names it.
            std::shared_ptr<Material> material(const Json& indexJson)
            {
                const int index = indexJson.is_number_integer() ? indexJson.get<int>() : -1;
                if (index < 0 || index >= static_cast<int>(_materials.size())) {
                    return _defaultMaterial;
                }
                auto& slot = _materials[static_cast<size_t>(index)];
                if (!slot) {
                    auto created = std::make_shared<StandardMaterial>();
                    created->setName(arrayOf("materials")[static_cast<size_t>(index)].value("name", ""));
                    applyMaterial(index, *created);
                    slot = std::move(created);
                }
                return slot;
            }

            std::shared_ptr<Mesh> mesh(const Json& indexJson)
            {
                const int index = indexJson.is_number_integer() ? indexJson.get<int>() : -1;
                if (index < 0 || index >= static_cast<int>(_meshes.size())) {
                    warn("mesh " + std::to_string(index) + " is not in the table");
                    return nullptr;
                }
                auto& slot = _meshes[static_cast<size_t>(index)];
                if (slot) {
                    return slot;
                }
                const Json& entry = arrayOf("meshes")[static_cast<size_t>(index)];
                const auto vertexCount = static_cast<size_t>(std::max(entry.value("vertexCount", 0), 0));
                std::vector<uint8_t> vertexBytes;
                std::vector<uint8_t> indexBytes;
                if (!base64Decode(entry.value("vertices", ""), vertexBytes) ||
                    !base64Decode(entry.value("indices", ""), indexBytes) ||
                    vertexBytes.size() != vertexCount * kPackedFloats * sizeof(float) || vertexCount < 3 ||
                    indexBytes.size() % (3 * sizeof(uint32_t)) != 0) {
                    warn("mesh " + std::to_string(index) + " is malformed");
                    return nullptr;
                }
                std::vector<float> floats(vertexCount * kPackedFloats);
                std::memcpy(floats.data(), vertexBytes.data(), vertexBytes.size());
                PrimitiveGeometry geometry;
                geometry.indices.resize(indexBytes.size() / sizeof(uint32_t));
                std::memcpy(geometry.indices.data(), indexBytes.data(), indexBytes.size());
                for (const uint32_t i : geometry.indices) {
                    if (i >= vertexCount) {
                        warn("mesh " + std::to_string(index) + " has an index past its vertices");
                        return nullptr;
                    }
                }
                for (size_t v = 0; v < vertexCount; ++v) {
                    const float* p = floats.data() + v * kPackedFloats;
                    geometry.positions.insert(geometry.positions.end(), {p[0], p[1], p[2]});
                    geometry.normals.insert(geometry.normals.end(), {p[3], p[4], p[5]});
                    geometry.uvs.insert(geometry.uvs.end(), {p[6], p[7]});
                    geometry.tangents.insert(geometry.tangents.end(), {p[8], p[9], p[10], p[11]});
                    geometry.uvs1.insert(geometry.uvs1.end(), {p[12], p[13]});
                }
                slot = createMeshFromGeometry(_engine.graphicsDevice(), geometry);
                return slot;
            }

            // The saved properties of one type on its target, in the type's own order; entity
            // references wait for every entity to exist.
            void applyProperties(const TypeDesc& type, void* target, const Json& properties, const std::string& user,
                const std::string& prefix, Entity* entity = nullptr)
            {
                for (const PropertyDesc& property : type.properties) {
                    const auto it = properties.find(prefix + property.name);
                    if (it == properties.end()) {
                        continue;
                    }
                    if (!it->is_string()) {
                        warn(user + ": " + prefix + property.name + " is not text");
                        continue;
                    }
                    if (property.readOnly()) {
                        continue;
                    }
                    PropertyValue value;
                    if (!parsePropertyValue(property, it->get<std::string>(), value)) {
                        warn(user + ": " + prefix + property.name + " = '" + it->get<std::string>() + "' is not a " +
                            valueTypeName(property.type));
                        continue;
                    }
                    if (property.type == ValueType::EntityRef && entity) {
                        _references.push_back({entity, &type, &property, std::get<EntityId>(value)});
                        continue;
                    }
                    if (const PropertyStatus status = PropertyRegistry::set(property, target, value);
                        status != PropertyStatus::Ok) {
                        warn(user + ": " + prefix + property.name + ": " + propertyStatusName(status));
                    }
                }
            }

            Entity* findModelChild(Entity& parent, const std::string& name)
            {
                for (const auto& child : parent.children()) {
                    auto* entity = dynamic_cast<Entity*>(child.get());
                    if (entity && entity->fromAsset() && entity->name() == name && !_claimed.contains(entity)) {
                        return entity;
                    }
                }
                return nullptr;
            }

            Entity* instantiateModel(const std::string& file, Entity& parent)
            {
                const std::filesystem::path path = resolve(file);
                std::error_code error;
                if (!std::filesystem::is_regular_file(path, error)) {
                    warn("no model file '" + path.string() + "'");
                    return nullptr;
                }
                // Its entities co-own their meshes and materials, so the asset may go.
                Asset asset(path.filename().string(), AssetType::CONTAINER, path.string());
                auto* container = asset.resourceAs<ContainerResource>();
                Entity* model = container ? container->instantiateRenderEntity() : nullptr;
                if (!model) {
                    warn("the model '" + path.string() + "' could not be read");
                    return nullptr;
                }
                model->setEngine(&_engine);
                parent.addChild(model);
                return model;
            }

            Entity* readEntity(const Json& json, Entity& parent, Entity* existing)
            {
                if (!json.is_object()) {
                    return nullptr;
                }
                const Json properties = json.contains("properties") && json["properties"].is_object()
                    ? json["properties"] : Json::object();
                const std::string savedName = properties.value("node.name", "");

                Entity* entity = existing;
                if (!entity && json.contains("asset") && json["asset"].is_string()) {
                    entity = instantiateModel(json["asset"].get<std::string>(), parent);
                    if (!entity) {
                        return nullptr;
                    }
                } else if (!entity) {
                    auto created = std::make_unique<Entity>();
                    created->setEngine(&_engine);
                    entity = created.get();
                    parent.addChild(std::move(created));
                }
                _claimed.insert(entity);
                if (json.contains("id") && json["id"].is_number_unsigned()) {
                    _ids[json["id"].get<uint64_t>()] = entity;
                }
                const std::string user = "'" + (savedName.empty() ? entity->name() : savedName) + "'";

                std::unordered_set<std::string> components;
                if (const auto it = json.find("components"); it != json.end() && it->is_array()) {
                    for (const Json& name : *it) {
                        if (name.is_string()) {
                            components.insert(name.get<std::string>());
                        }
                    }
                }
                for (const auto& type : _registry.types()) {
                    if (!type->resolve) {
                        continue;
                    }
                    void* target = type->resolve(*entity);
                    if (!target && components.contains(type->name)) {
                        if (!type->isComponent() || !type->addTo(*entity) || !(target = type->resolve(*entity))) {
                            warn(user + ": a " + type->name + " component could not be added");
                            continue;
                        }
                    }
                    const std::string prefix = type->name + ".";
                    if (!target) {
                        for (auto it = properties.begin(); it != properties.end(); ++it) {
                            if (it.key().starts_with(prefix)) {
                                warn(user + ": has no " + type->name + " for its saved properties");
                                break;
                            }
                        }
                        continue;
                    }
                    applyProperties(*type, target, properties, user, prefix, entity);
                }
                for (auto it = properties.begin(); it != properties.end(); ++it) {
                    if (const auto [type, property] = _registry.find(it.key()); !type || !property) {
                        warn(user + ": no property " + it.key());
                    }
                }

                if (auto* render = entity->findComponent<RenderComponent>()) {
                    readRender(json, *render, *entity, existing != nullptr || json.contains("asset"), user);
                }
                if (const auto decalJson = json.find("decal"); decalJson != json.end() && decalJson->is_object()) {
                    if (auto* decal = entity->findComponent<DecalComponent>()) {
                        if (decalJson->contains("image")) {
                            const LoadedTexture loaded = texture((*decalJson)["image"]);
                            decal->setTexture(loaded.texture, loaded.owner);
                        }
                        if (decalJson->contains("normalMap")) {
                            const LoadedTexture loaded = texture((*decalJson)["normalMap"]);
                            decal->setNormalMap(loaded.texture, loaded.owner);
                        }
                    }
                }

                if (const auto it = json.find("children"); it != json.end() && it->is_array()) {
                    for (const Json& childJson : *it) {
                        Entity* match = nullptr;
                        if (childJson.is_object() && childJson.value("fromAsset", false)) {
                            const std::string name = childJson.contains("properties")
                                ? childJson["properties"].value("node.name", "") : "";
                            match = findModelChild(*entity, name);
                            if (!match) {
                                warn(user + ": the model has no entity '" + name + "' any more; its edits are lost");
                                continue;
                            }
                        }
                        readEntity(childJson, *entity, match);
                    }
                }
                return entity;
            }

            void readRender(const Json& json, RenderComponent& render, Entity& entity, const bool fromModel,
                const std::string& user)
            {
                const Json materials = json.contains("materials") && json["materials"].is_array()
                    ? json["materials"] : Json::array();
                if (fromModel) {
                    // The model's own materials take the saved edits.
                    const auto& instances = render.meshInstances();
                    for (size_t i = 0; i < materials.size() && i < instances.size(); ++i) {
                        const int index = materials[i].is_number_integer() ? materials[i].get<int>() : -1;
                        auto* standard = instances[i] ? dynamic_cast<StandardMaterial*>(instances[i]->material()) : nullptr;
                        if (index >= 0 && index < static_cast<int>(_materials.size()) && standard &&
                            _modelMaterialsApplied.insert(standard).second) {
                            applyMaterial(index, *standard);
                        }
                    }
                    return;
                }
                if (const auto meshes = json.find("meshes"); meshes != json.end() && meshes->is_array()) {
                    render.setType("asset");
                    render.clearMeshInstances();
                    for (size_t i = 0; i < meshes->size(); ++i) {
                        std::shared_ptr<Mesh> built = mesh((*meshes)[i]);
                        if (!built) {
                            continue;
                        }
                        std::shared_ptr<Material> mat = material(i < materials.size() ? materials[i] : Json());
                        render.addMeshInstance(std::make_unique<MeshInstance>(std::move(built), mat, &entity));
                        render.setMaterial(mat.get());
                    }
                    return;
                }
                if (!materials.empty()) {
                    std::shared_ptr<Material> mat = material(materials[0]);
                    if (!mat) {
                        warn(user + ": no material to draw with");
                        return;
                    }
                    render.setMaterial(mat.get());
                    for (MeshInstance* meshInstance : render.meshInstances()) {
                        if (meshInstance) {
                            meshInstance->setMaterial(mat);
                        }
                    }
                }
            }

            void resolveReferences()
            {
                for (const Reference& reference : _references) {
                    EntityId mapped{};
                    if (reference.saved.value != 0) {
                        if (const auto it = _ids.find(reference.saved.value); it != _ids.end()) {
                            mapped = it->second->id();
                        } else {
                            warn(describe(*reference.entity) + ": " + reference.type->name + "." +
                                reference.property->name + " names an entity that was not saved");
                            continue;
                        }
                    }
                    if (void* target = reference.type->resolve(*reference.entity)) {
                        PropertyRegistry::set(*reference.property, target, PropertyValue(mapped));
                    }
                }
            }

            void readScene(const Json& json, Scene& scene)
            {
                if (!json.is_object()) {
                    return;
                }
                if (const TypeDesc* type = _registry.type("scene"); type && json.contains("properties")) {
                    applyProperties(*type, &scene, json["properties"], "the scene", "");
                }
                if (json.contains("envAtlas")) {
                    const LoadedTexture loaded = texture(json["envAtlas"]);
                    if (loaded.texture) {
                        scene.setEnvAtlas(loaded.texture);
                        _result.sceneResources.push_back(loaded.owner);
                    }
                }
            }

            struct Reference
            {
                Entity* entity;
                const TypeDesc* type;
                const PropertyDesc* property;
                EntityId saved;
            };

            Engine& _engine;
            const Json& _document;
            const SceneLoadOptions& _options;
            SceneLoadResult& _result;
            const PropertyRegistry& _registry;
            std::shared_ptr<Material> _defaultMaterial;

            std::vector<std::optional<LoadedTexture>> _textures;
            std::vector<std::shared_ptr<Material>> _materials;
            std::vector<std::shared_ptr<Mesh>> _meshes;
            std::unordered_map<uint64_t, Entity*> _ids;
            std::unordered_set<const Entity*> _claimed;
            std::unordered_set<const StandardMaterial*> _modelMaterialsApplied;
            std::vector<Reference> _references;
        };
    }

    std::string saveScene(Engine& engine, const SceneSaveOptions& options, std::vector<std::string>* warnings)
    {
        SceneWriter writer(engine, options, warnings);
        return writer.write().dump(2);
    }

    bool saveSceneFile(Engine& engine, const std::filesystem::path& file, SceneSaveOptions options,
        std::vector<std::string>* warnings)
    {
        if (options.baseDirectory.empty()) {
            std::error_code error;
            options.baseDirectory = std::filesystem::absolute(file, error).parent_path();
        }
        const std::string text = saveScene(engine, options, warnings);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (!out) {
            spdlog::error("Scene save: cannot write '{}'", file.string());
            return false;
        }
        out << text << '\n';
        return static_cast<bool>(out);
    }

    SceneLoadResult loadScene(Engine& engine, const std::string_view document, const SceneLoadOptions& options)
    {
        SceneLoadResult result;
        const Json json = Json::parse(document, nullptr, false);
        if (json.is_discarded() || !json.is_object()) {
            result.error = "not a JSON document";
        } else if (json.value("format", "") != kFormat) {
            result.error = "not a VisuTwin scene (format is not \"" + std::string(kFormat) + "\")";
        } else if (!json.contains("version") || !json["version"].is_number_integer() ||
            json["version"].get<int>() > kVersion || json["version"].get<int>() < 1) {
            result.error = "a scene version this engine cannot read";
        }
        if (!result.error.empty()) {
            spdlog::error("Scene load: {}", result.error);
            return result;
        }
        SceneReader reader(engine, json, options, result);
        reader.read();
        result.ok = true;
        return result;
    }

    SceneLoadResult loadSceneFile(Engine& engine, const std::filesystem::path& file, SceneLoadOptions options)
    {
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            SceneLoadResult result;
            result.error = "cannot read '" + file.string() + "'";
            spdlog::error("Scene load: {}", result.error);
            return result;
        }
        std::ostringstream text;
        text << in.rdbuf();
        if (options.baseDirectory.empty()) {
            options.baseDirectory = file.parent_path();
        }
        return loadScene(engine, text.str(), options);
    }
}

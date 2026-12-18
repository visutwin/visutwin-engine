// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// See picker.h: an id buffer rendered with the pick variant and read back, and a bounds
// fallback for a device that cannot.
//
#include "picker.h"

#include "framework/components/componentRegistry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

#include <spdlog/spdlog.h>

#include "core/math/color.h"
#include "core/math/matrix4.h"
#include "core/math/vector4.h"
#include "core/shape/ray.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/render/renderComponent.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderPass.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "scene/camera.h"
#include "scene/layer.h"
#include "scene/materials/material.h"
#include "scene/materials/standardMaterial.h"
#include "scene/meshInstance.h"
#include "scene/morphInstance.h"
#include "scene/renderer/forwardRenderer.h"

namespace visutwin::canvas
{
    namespace
    {
        // No component names this layer, so the cull finds only the picker's clones.
        constexpr int kPickLayerId = 0x7FFF0001;

        // Unprojected through the pixel's CENTRE; the far plane shows nothing.
        std::optional<Vector3> unprojectPixel(const Matrix4& inverseViewProjection, const int x, const int y,
            const int width, const int height, const float depth)
        {
            if (!(depth < 1.0f)) {
                return std::nullopt;
            }
            const float ndcX = (static_cast<float>(x) + 0.5f) / static_cast<float>(width) * 2.0f - 1.0f;
            const float ndcY = 1.0f - (static_cast<float>(y) + 0.5f) / static_cast<float>(height) * 2.0f;
            // Window depth is the GL-style NDC z remapped to [0, 1].
            const Vector4 world = inverseViewProjection * Vector4(ndcX, ndcY, depth * 2.0f - 1.0f, 1.0f);
            if (std::abs(world.getW()) < 1e-12f) {
                return std::nullopt;
            }
            return world.perspectiveDivide();
        }

        // 24-bit id in rgb (0 = nothing), exact through RGBA8.
        Color idColor(const uint32_t id)
        {
            return Color(static_cast<float>(id & 0xFFu) / 255.0f,
                static_cast<float>((id >> 8) & 0xFFu) / 255.0f,
                static_cast<float>((id >> 16) & 0xFFu) / 255.0f, 1.0f);
        }
    }

    Picker::Picker(Engine* app, const int width, const int height, const bool depth)
        : _app(app), _depth(depth)
    {
        resize(width, height);
    }

    Picker::~Picker()
    {
        for (const auto& weak : _queries) {
            if (const auto query = weak.lock()) {
                query->cancelled = true;
            }
        }
        if (_app && _app->renderer() && _pickLayer && _camera && _camera->camera()) {
            _app->renderer()->invalidateCulledInstances(_camera->camera(), _pickLayer.get());
        }
    }

    void Picker::dropCamera()
    {
        // The cull cache keeps a set for (camera, pick layer); it goes while the camera exists.
        if (_app && _app->renderer() && _pickLayer && _camera && _camera->camera()) {
            _app->renderer()->invalidateCulledInstances(_camera->camera(), _pickLayer.get());
        }
        _camera = nullptr;
        _candidates.clear();
        _candidateIndex.clear();
        _idBufferValid = false;
        _idPassDrawn = false;
    }

    void Picker::forgetCamera()
    {
        dropCamera();
        _cameraWatch.reset();
    }

    void Picker::resize(const int width, const int height)
    {
        const int newWidth = std::max(1, width);
        const int newHeight = std::max(1, height);
        if (newWidth == _width && newHeight == _height) {
            return;
        }
        _width = newWidth;
        _height = newHeight;
        // The id pixels and the candidates' projected bounds are in the old size's pixels.
        _candidates.clear();
        _candidateIndex.clear();
        _idPixels.clear();
        _depthPixels.clear();
        _idBufferValid = false;
        _idPassDrawn = false;
    }

    void Picker::beginPrepare(CameraComponent* camera, Scene* scene, const std::vector<int>& layers)
    {
        if (camera != _camera) {
            forgetCamera();
            _camera = camera;
            if (_camera && _camera->entity()) {
                // dropCamera, not forgetCamera: a watch's callback must not reset the watch.
                _cameraWatch.watch(_camera->entity(), [this] { dropCamera(); });
            }
        }
        _scene = scene;
        _layers = layers.empty() ? (_camera ? _camera->layers() : std::vector<int>{}) : layers;
        _candidates.clear();
        _candidateIndex.clear();
        _idBufferValid = false;
        _idPassDrawn = false;
    }

    void Picker::prepare(CameraComponent* camera, Scene* scene, const std::vector<int>& layers)
    {
        beginPrepare(camera, scene, layers);
        if (!_camera || !_camera->camera() || !_camera->entity()) {
            return;
        }

        collectCandidates();
        _idPassDrawn = drawIdPass();
        _idBufferValid = _idPassDrawn && readIdBuffer();
    }

    void Picker::prepareAsync(CameraComponent* camera, Scene* scene, const std::vector<int>& layers)
    {
        beginPrepare(camera, scene, layers);
        if (!_camera || !_camera->camera() || !_camera->entity()) {
            return;
        }

        collectCandidates();
        _idPassDrawn = drawIdPass();
    }

    void Picker::collectCandidates()
    {
        const Vector3 cameraPos = _camera->entity()->position();
        const Matrix4 view = _camera->entity()->worldTransform().inverse();
        const Matrix4& projection = _camera->camera()->projectionMatrix();

        for (auto* renderComponent : instancesOf<RenderComponent>(_app ? &_app->components() : nullptr)) {
            if (!renderComponent || !renderComponent->active()) {
                continue;
            }

            if (!isLayerAllowed(renderComponent->layers())) {
                continue;
            }

            for (auto* meshInstance : renderComponent->meshInstances()) {
                // Hidden instances (batched, or hidden by the app) and ones that opt out are not candidates.
                if (!meshInstance || !meshInstance->node() || !meshInstance->visible() || !meshInstance->pick()) {
                    continue;
                }

                const BoundingBox aabb = meshInstance->aabb();
                const Vector3 center = aabb.center();
                const Vector3 half = aabb.halfExtents();

                std::array<Vector3, 8> corners = {{
                    center + half * Vector3(-1.0f, -1.0f, -1.0f),
                    center + half * Vector3( 1.0f, -1.0f, -1.0f),
                    center + half * Vector3(-1.0f,  1.0f, -1.0f),
                    center + half * Vector3( 1.0f,  1.0f, -1.0f),
                    center + half * Vector3(-1.0f, -1.0f,  1.0f),
                    center + half * Vector3( 1.0f, -1.0f,  1.0f),
                    center + half * Vector3(-1.0f,  1.0f,  1.0f),
                    center + half * Vector3( 1.0f,  1.0f,  1.0f)
                }};

                bool anyProjected = false;
                float minX = std::numeric_limits<float>::max();
                float minY = std::numeric_limits<float>::max();
                float maxX = std::numeric_limits<float>::lowest();
                float maxY = std::numeric_limits<float>::lowest();

                for (const auto& corner : corners) {
                    float sx = 0.0f;
                    float sy = 0.0f;
                    if (!projectPoint(view, projection, corner, sx, sy)) {
                        continue;
                    }
                    anyProjected = true;
                    minX = std::min(minX, sx);
                    minY = std::min(minY, sy);
                    maxX = std::max(maxX, sx);
                    maxY = std::max(maxY, sy);
                }

                if (!anyProjected) {
                    continue;
                }

                Candidate candidate;
                candidate.meshInstance = meshInstance;
                candidate.minX = minX;
                candidate.minY = minY;
                candidate.maxX = maxX;
                candidate.maxY = maxY;
                const Vector3 delta = center - cameraPos;
                candidate.distanceSq = delta.lengthSquared();
                candidate.bounds = BoundingSphere(center, std::max(half.length(), 0.001f));

                _candidateIndex[candidate.meshInstance] = _candidates.size();
                _candidates.push_back(candidate);
            }
        }
    }

    void Picker::ensureTargets()
    {
        auto device = _app ? _app->graphicsDevice() : nullptr;
        if (!device) {
            return;
        }
        if (_colorBuffer && static_cast<int>(_colorBuffer->width()) == _width &&
            static_cast<int>(_colorBuffer->height()) == _height) {
            return;
        }

        TextureOptions colorOptions;
        colorOptions.name = "PickerColor";
        colorOptions.width = static_cast<uint32_t>(_width);
        colorOptions.height = static_cast<uint32_t>(_height);
        colorOptions.format = PixelFormat::PIXELFORMAT_RGBA8;
        colorOptions.mipmaps = false;
        colorOptions.minFilter = FilterMode::FILTER_NEAREST;
        colorOptions.magFilter = FilterMode::FILTER_NEAREST;
        _colorBuffer = std::make_shared<Texture>(device.get(), colorOptions);

        TextureOptions depthOptions = colorOptions;
        depthOptions.name = "PickerDepth";
        depthOptions.format = PixelFormat::PIXELFORMAT_DEPTH;
        _depthBuffer = std::make_shared<Texture>(device.get(), depthOptions);

        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = _colorBuffer.get();
        targetOptions.depthBuffer = _depthBuffer.get();
        targetOptions.depth = true;
        targetOptions.samples = 1;
        targetOptions.name = "PickerTarget";
        _renderTarget = device->createRenderTarget(targetOptions);
    }

    Picker::PickDraw& Picker::pickDrawFor(MeshInstance* source, const uint32_t id)
    {
        PickDraw& draw = _pickDraws[source];
        Material* sourceMaterial = source->material();
        const uint64_t sourceVersion = sourceMaterial ? sourceMaterial->uniformsVersion() : 0;
        const bool stale = !draw.clone || draw.mesh != source->mesh() || draw.node != source->node() ||
            draw.sourceMaterial != sourceMaterial || draw.sourceVersion != sourceVersion;
        if (stale) {
            // A clone keeps alpha test, dither, cull and textures; drawn opaque so transparents pick too.
            draw.material = sourceMaterial ? sourceMaterial->clone() : std::make_shared<StandardMaterial>();
            if (draw.material->alphaMode() == AlphaMode::BLEND) {
                draw.material->setAlphaMode(AlphaMode::OPAQUE);
            }
            draw.clone = source->cloneFor(source->node());
            draw.clone->setMaterial(draw.material);
            draw.mesh = source->mesh();
            draw.node = source->node();
            draw.sourceMaterial = sourceMaterial;
            draw.sourceVersion = sourceVersion;
            draw.id = 0;
        }
        if (draw.id != id) {
            draw.material->setPick(true, idColor(id));
            draw.id = id;
        }
        // A morph's weights are per-instance state the clone copied once; keep them current.
        if (const MorphInstance* morph = source->morphInstance()) {
            if (MorphInstance* cloneMorph = draw.clone->morphInstance()) {
                for (int i = 0; i < morph->weightCount() && i < cloneMorph->weightCount(); ++i) {
                    cloneMorph->setWeight(i, morph->weight(i));
                }
            }
        }
        draw.used = true;
        return draw;
    }

    std::shared_ptr<Picker::AsyncQuery> Picker::trackQuery()
    {
        std::erase_if(_queries, [](const std::weak_ptr<AsyncQuery>& query) { return query.expired(); });
        auto query = std::make_shared<AsyncQuery>();
        if (const auto device = _app ? _app->graphicsDevice() : nullptr) {
            query->framesEnded = device->framesEnded();
        }
        _queries.push_back(query);
        return query;
    }

    bool Picker::drawIdPass()
    {
        auto device = _app ? _app->graphicsDevice() : nullptr;
        auto renderer = _app ? _app->renderer() : nullptr;
        if (!device || !renderer) {
            return false;
        }
        ensureTargets();
        if (!_renderTarget) {
            return false;
        }

        // A query not staged yet would read this pass with the last one's ids.
        for (const auto& weak : _queries) {
            if (const auto query = weak.lock(); query && query->framesEnded == device->framesEnded()) {
                query->stale = true;
            }
        }

        // One id per candidate, a stand-in drawn for each.
        for (auto& [source, draw] : _pickDraws) {
            draw.used = false;
        }
        auto ids = std::make_shared<std::vector<MeshInstance*>>();
        ids->reserve(_candidates.size());
        std::vector<MeshInstance*> clones;
        clones.reserve(_candidates.size());
        for (const auto& candidate : _candidates) {
            const auto id = static_cast<uint32_t>(ids->size() + 1);
            if (id > 0xFFFFFFu) {
                break;
            }
            clones.push_back(pickDrawFor(candidate.meshInstance, id).clone.get());
            ids->push_back(candidate.meshInstance);
        }
        _idToMeshInstance = std::move(ids);
        for (auto it = _pickDraws.begin(); it != _pickDraws.end();) {
            it = it->second.used ? std::next(it) : _pickDraws.erase(it);
        }

        Camera* camera = _camera->camera();
        if (!_pickLayer) {
            _pickLayer = std::make_unique<Layer>("Picker", kPickLayerId);
        }
        // Last prepare's clones are freed with their pick draws above: none may stay listed.
        _pickLayer->clearMeshInstances();
        _pickLayer->addMeshInstances(clones);
        renderer->invalidateCulledInstances(camera, _pickLayer.get());

        RenderPass pass(device);
        pass.init(_renderTarget);
        const Color clearColor(0.0f, 0.0f, 0.0f, 0.0f);
        const float clearDepth = 1.0f;
        pass.setClearColor(&clearColor);
        pass.setClearDepth(&clearDepth);
        for (const auto& ops : pass.colorArrayOps()) {
            ops->store = true;
        }
        if (pass.depthStencilOps()) {
            pass.depthStencilOps()->storeDepth = true;
        }

        device->beginOfflineWork();
        device->startRenderPass(&pass);
        renderer->renderForwardLayer(camera, _renderTarget.get(), _pickLayer.get(), false);
        device->endRenderPass(&pass);
        device->endOfflineWork();

        const Matrix4 view = _camera->entity()->worldTransform().inverse();
        _inverseViewProjection = (camera->projectionMatrix() * view).inverse();
        return true;
    }

    bool Picker::readIdBuffer()
    {
        std::vector<uint8_t> pixels;
        const size_t pixelCount = static_cast<size_t>(_width) * static_cast<size_t>(_height);
        if (!_colorBuffer->read(pixels) || pixels.size() < pixelCount * 4) {
            return false;
        }
        _idPixels = std::move(pixels);

        _depthPixels.clear();
        if (_depth) {
            std::vector<uint8_t> depthBytes;
            if (_depthBuffer->read(depthBytes) && depthBytes.size() >= pixelCount * sizeof(float)) {
                _depthPixels.resize(pixelCount);
                std::memcpy(_depthPixels.data(), depthBytes.data(), pixelCount * sizeof(float));
            } else {
                spdlog::warn("Picker: the depth buffer could not be read back; getWorldPoint has no answer");
            }
        }
        return true;
    }

    std::vector<MeshInstance*> Picker::getSelection(const int x, const int y, const int width, const int height) const
    {
        if (!_camera) {
            return {};
        }
        const Rect rect = sanitizeRect(x, y, width, height);
        if (!_idBufferValid) {
            return boundsSelection(rect);
        }

        std::vector<MeshInstance*> selection;
        std::unordered_set<uint32_t> seen;
        for (int py = rect.y; py < rect.y + rect.height; ++py) {
            for (int px = rect.x; px < rect.x + rect.width; ++px) {
                const size_t i = (static_cast<size_t>(py) * static_cast<size_t>(_width) + static_cast<size_t>(px)) * 4;
                const uint32_t id = static_cast<uint32_t>(_idPixels[i]) |
                    (static_cast<uint32_t>(_idPixels[i + 1]) << 8) | (static_cast<uint32_t>(_idPixels[i + 2]) << 16);
                if (id == 0 || id > _idToMeshInstance->size() || !seen.insert(id).second) {
                    continue;
                }
                selection.push_back((*_idToMeshInstance)[id - 1]);
            }
        }
        return selection;
    }

    MeshInstance* Picker::getSelectionSingle(const int x, const int y) const
    {
        const auto selection = getSelection(x, y, 1, 1);
        return selection.empty() ? nullptr : selection.front();
    }

    std::optional<Vector3> Picker::getWorldPoint(const int x, const int y) const
    {
        if (!_depth || !_camera) {
            return std::nullopt;
        }
        if (!_idBufferValid) {
            return boundsWorldPoint(x, y);
        }
        if (_depthPixels.empty()) {
            return std::nullopt;
        }

        const Rect rect = sanitizeRect(x, y, 1, 1);
        const float depth = _depthPixels[static_cast<size_t>(rect.y) * static_cast<size_t>(_width) +
            static_cast<size_t>(rect.x)];
        return unprojectPixel(_inverseViewProjection, rect.x, rect.y, _width, _height, depth);
    }

    void Picker::getSelectionAsync(const int x, const int y, const int width, const int height,
        SelectionCallback callback)
    {
        if (!callback) {
            return;
        }
        if (_camera && _idPassDrawn && _colorBuffer) {
            const Rect rect = sanitizeRect(x, y, width, height);
            const size_t pixelCount = static_cast<size_t>(rect.width) * static_cast<size_t>(rect.height);
            // Shared with the read's callback, so a device that refuses the read leaves it here.
            const auto shared = std::make_shared<SelectionCallback>(std::move(callback));
            const bool queued = _colorBuffer->readAsync(
                [query = trackQuery(), shared, ids = _idToMeshInstance, pixelCount](const uint8_t* data,
                    const size_t size) {
                    if (query->cancelled) {
                        return;
                    }
                    std::vector<MeshInstance*> selection;
                    if (!query->stale && data && size >= pixelCount * 4) {
                        std::unordered_set<uint32_t> seen;
                        for (size_t i = 0; i < pixelCount * 4; i += 4) {
                            const uint32_t id = static_cast<uint32_t>(data[i]) |
                                (static_cast<uint32_t>(data[i + 1]) << 8) | (static_cast<uint32_t>(data[i + 2]) << 16);
                            if (id != 0 && id <= ids->size() && seen.insert(id).second) {
                                selection.push_back((*ids)[id - 1]);
                            }
                        }
                    }
                    (*shared)(selection);
                },
                static_cast<uint32_t>(rect.x), static_cast<uint32_t>(rect.y),
                static_cast<uint32_t>(rect.width), static_cast<uint32_t>(rect.height));
            if (queued) {
                return;
            }
            callback = std::move(*shared);
        }
        callback(getSelection(x, y, width, height));
    }

    void Picker::getWorldPointAsync(const int x, const int y, WorldPointCallback callback)
    {
        if (!callback) {
            return;
        }
        if (_depth && _camera && _idPassDrawn && _depthBuffer) {
            const Rect rect = sanitizeRect(x, y, 1, 1);
            const auto shared = std::make_shared<WorldPointCallback>(std::move(callback));
            const bool queued = _depthBuffer->readAsync(
                [query = trackQuery(), shared, inverse = _inverseViewProjection, rect, width = _width,
                    height = _height](const uint8_t* data, const size_t size) {
                    if (query->cancelled) {
                        return;
                    }
                    std::optional<Vector3> point;
                    if (!query->stale && data && size >= sizeof(float)) {
                        float depth = 1.0f;
                        std::memcpy(&depth, data, sizeof(float));
                        point = unprojectPixel(inverse, rect.x, rect.y, width, height, depth);
                    }
                    (*shared)(point);
                },
                static_cast<uint32_t>(rect.x), static_cast<uint32_t>(rect.y), 1, 1);
            if (queued) {
                return;
            }
            callback = std::move(*shared);
        }
        callback(getWorldPoint(x, y));
    }

    // Bounds fallback: projected boxes overlapping the rect, nearest first.
    std::vector<MeshInstance*> Picker::boundsSelection(const Rect& rect) const
    {
        std::vector<MeshInstance*> selection;
        const float rectMaxX = static_cast<float>(rect.x + rect.width);
        const float rectMaxY = static_cast<float>(rect.y + rect.height);

        std::unordered_set<MeshInstance*> seen;
        for (const auto& candidate : _candidates) {
            if (!candidate.meshInstance) {
                continue;
            }

            if (candidate.maxX < static_cast<float>(rect.x) || candidate.minX > rectMaxX ||
                candidate.maxY < static_cast<float>(rect.y) || candidate.minY > rectMaxY) {
                continue;
            }

            if (seen.insert(candidate.meshInstance).second) {
                selection.push_back(candidate.meshInstance);
            }
        }

        std::sort(selection.begin(), selection.end(), [&](const MeshInstance* a, const MeshInstance* b) {
            const auto ita = _candidateIndex.find(a);
            const auto itb = _candidateIndex.find(b);
            if (ita == _candidateIndex.end() || itb == _candidateIndex.end()) {
                return a < b;
            }
            return _candidates[ita->second].distanceSq < _candidates[itb->second].distanceSq;
        });

        return selection;
    }

    // Bounds fallback (DEVIATION, picker.h): a pixel ray against bounding SPHERES.
    std::optional<Vector3> Picker::boundsWorldPoint(const int x, const int y) const
    {
        Vector3 rayOrigin;
        Vector3 rayDirection;
        if (!buildRay(x, y, rayOrigin, rayDirection)) {
            return std::nullopt;
        }

        const auto selected = boundsSelection(sanitizeRect(x, y, 1, 1));
        if (selected.empty()) {
            return std::nullopt;
        }

        Ray ray(rayOrigin, rayDirection);
        float nearestDistanceSq = std::numeric_limits<float>::max();
        std::optional<Vector3> nearestPoint;

        for (auto* meshInstance : selected) {
            const auto it = _candidateIndex.find(meshInstance);
            if (it == _candidateIndex.end()) {
                continue;
            }

            Vector3 hitPoint;
            if (!_candidates[it->second].bounds.intersectsRay(ray, &hitPoint)) {
                continue;
            }

            const float hitDistanceSq = (hitPoint - rayOrigin).lengthSquared();
            if (hitDistanceSq < nearestDistanceSq) {
                nearestDistanceSq = hitDistanceSq;
                nearestPoint = hitPoint;
            }
        }

        return nearestPoint;
    }

    bool Picker::projectPoint(const Matrix4& viewMatrix, const Matrix4& projMatrix, const Vector3& worldPos,
        float& outX, float& outY) const
    {
        const Vector3 viewPos = viewMatrix.transformPoint(worldPos);
        if (viewPos.getZ() >= 0.0f) {
            return false;
        }

        const Vector4 clipPos = projMatrix * Vector4(viewPos, 1.0f);
        if (std::abs(clipPos.getW()) < 1e-6f) {
            return false;
        }

        const Vector3 ndc = clipPos.perspectiveDivide();
        const float ndcX = ndc.getX();
        const float ndcY = ndc.getY();

        outX = (ndcX * 0.5f + 0.5f) * static_cast<float>(_width);
        outY = (1.0f - (ndcY * 0.5f + 0.5f)) * static_cast<float>(_height);
        return true;
    }

    bool Picker::buildRay(const int x, const int y, Vector3& outOrigin, Vector3& outDirection) const
    {
        if (!_camera || !_camera->camera() || !_camera->entity()) {
            return false;
        }

        // Through the CENTRE of the clamped pixel.
        const Rect rect = sanitizeRect(x, y, 1, 1);
        const float px = static_cast<float>(rect.x) + 0.5f;
        const float py = static_cast<float>(rect.y) + 0.5f;

        const float ndcX = (px / static_cast<float>(_width)) * 2.0f - 1.0f;
        const float ndcY = 1.0f - (py / static_cast<float>(_height)) * 2.0f;

        const Matrix4 viewMatrix = _camera->entity()->worldTransform().inverse();
        const Matrix4 viewProjection = _camera->camera()->projectionMatrix() * viewMatrix;
        const Matrix4 invViewProjection = viewProjection.inverse();

        // GL-style NDC z: the ray starts at the NEAR plane (-1), so the nearest hit is the near side.
        Vector4 nearClip(ndcX, ndcY, -1.0f, 1.0f);
        Vector4 farClip(ndcX, ndcY, 1.0f, 1.0f);

        nearClip = invViewProjection * nearClip;
        farClip = invViewProjection * farClip;

        if (std::abs(nearClip.getW()) < 1e-6f || std::abs(farClip.getW()) < 1e-6f) {
            return false;
        }

        const Vector3 nearWorld = nearClip.perspectiveDivide();
        const Vector3 farWorld = farClip.perspectiveDivide();

        const Vector3 dir = farWorld - nearWorld;
        if (dir.lengthSquared() < 1e-10f) {
            return false;
        }

        outOrigin = nearWorld;
        outDirection = dir.normalized();
        return true;
    }

    Picker::Rect Picker::sanitizeRect(int x, int y, int width, int height) const
    {
        x = std::clamp(x, 0, std::max(0, _width - 1));
        y = std::clamp(y, 0, std::max(0, _height - 1));
        width = std::max(1, width);
        height = std::max(1, height);
        width = std::min(width, _width - x);
        height = std::min(height, _height - y);
        return Rect{ x, y, width, height };
    }

    bool Picker::isLayerAllowed(const std::vector<int>& objectLayers) const
    {
        if (_layers.empty()) {
            return true;
        }

        return std::any_of(objectLayers.begin(), objectLayers.end(), [&](const int layer) {
            return std::find(_layers.begin(), _layers.end(), layer) != _layers.end();
        });
    }
}

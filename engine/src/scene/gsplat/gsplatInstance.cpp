// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#include "gsplatInstance.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "gsplatResource.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"

namespace visutwin::canvas
{
    GSplatInstance::GSplatInstance(const std::shared_ptr<GSplatResource>& resource)
        : _resource(resource)
    {
        // Identity order, so the frames before the first sort lands draw everything.
        const int numSplats = resource->numSplats();
        std::vector<uint32_t> identity(static_cast<size_t>(numSplats));
        for (int i = 0; i < numSplats; ++i) {
            identity[static_cast<size_t>(i)] = static_cast<uint32_t>(i);
        }
        std::vector<uint8_t> orderBytes(identity.size() * sizeof(uint32_t));
        std::memcpy(orderBytes.data(), identity.data(), orderBytes.size());

        auto orderFormat = std::make_shared<VertexFormat>(static_cast<int>(sizeof(uint32_t)), true, false);
        const auto& device = resource->device();
        const size_t numOrderBuffers =
            static_cast<size_t>(std::max(1, device->maxFramesInFlight()));
        _orderBuffers.resize(numOrderBuffers);
        for (auto& buffer : _orderBuffers) {
            VertexBufferOptions options;
            options.data = orderBytes;
            buffer = device->createVertexBuffer(orderFormat, numSplats, options);
            if (buffer) {
                buffer->markStorageUse();   // read as a storage buffer: vram.sb, all copies
            }
        }
        _visibleCount = static_cast<uint32_t>(numSplats);
    }

    namespace
    {
        std::atomic<int> gpuSortInstances{0};
    }

    GSplatInstance::~GSplatInstance()
    {
        if (_gpuSort) {
            --gpuSortInstances;
        }
    }

    void GSplatInstance::setGpuSort(const bool value)
    {
        if (value == _gpuSort) {
            return;
        }
        _gpuSort = value;
        gpuSortInstances += value ? 1 : -1;
        if (!value) {
            _gpuSorter.reset();
        }
    }

    GSplatGpuSorter* GSplatInstance::gpuSorter()
    {
        if (!_gpuSort) {
            return nullptr;
        }
        if (!_gpuSorter) {
            _gpuSorter = std::make_unique<GSplatGpuSorter>(_resource->device().get(),
                static_cast<uint32_t>(_resource->numSplats()));
        }
        return _gpuSorter->available() ? _gpuSorter.get() : nullptr;
    }

    int GSplatInstance::gpuSortInstanceCount()
    {
        return gpuSortInstances.load();
    }

    void GSplatInstance::update(const Vector3& cameraPosition, const Vector3& cameraForward,
        const Matrix4& model, const Matrix4& view, const Matrix4& projection,
        const float viewportWidth, const float viewportHeight, const bool sortOnThread)
    {
        // Sort in splat model space: transform the camera into local coordinates.
        const Matrix4 invModel = model.inverse();
        const Vector3 localPosition = invModel.transformPoint(cameraPosition);

        // The sort key is dot(localCenter, localDirection): weighting each local axis by the
        // model's basis vector projected on the view direction gives the true world depth for
        // ANY affine transform. The inverse-transformed view direction is wrong under
        // non-uniform scale.
        const Vector3 localDirection = sortDirection(model, cameraForward);
        if (sortOnThread) {
            // Made on first use: an instance sorted on the GPU never needs the thread or its
            // copy of the centers.
            if (!_sorter) {
                _sorter = std::make_unique<GSplatSorter>(_resource->data().centers());
            }
            _sorter->setCamera(localPosition, localDirection);
        }

        // Adopt a finished sort into the oldest buffer of the cycle, at most once a frame, so
        // the frames in flight keep reading intact data.
        const int renderVersion = _resource->device()->renderVersion();
        uint32_t visibleCount = 0;
        if (sortOnThread && renderVersion != _lastUploadVersion &&
            _sorter->fetchResult(_fetchScratch, visibleCount)) {
            const size_t next = (_activeOrderBuffer + 1) % _orderBuffers.size();
            if (_orderBuffers[next]->setData(_fetchScratch.data(), _fetchScratch.size() * sizeof(uint32_t))) {
                _activeOrderBuffer = next;
                _visibleCount = visibleCount;
                _lastUploadVersion = renderVersion;
            }
        }

        _gpuParams.modelView = view * model;
        _gpuParams.projection = projection;
        _gpuParams.viewport[0] = viewportWidth;
        _gpuParams.viewport[1] = viewportHeight;
        _gpuParams.viewport[2] = viewportWidth > 0.0f ? 1.0f / viewportWidth : 0.0f;
        _gpuParams.viewport[3] = viewportHeight > 0.0f ? 1.0f / viewportHeight : 0.0f;
        _gpuParams.splatCount = static_cast<uint32_t>(_resource->numSplats());
        _gpuParams.shBands = static_cast<uint32_t>(_resource->data().shBands());
    }

    GpuGSplatParams GSplatInstance::shadowParams(const Matrix4& model, const Matrix4& view,
        const Matrix4& projection, const float viewportWidth, const float viewportHeight,
        const bool orthographic, const int vsmMode, const float farClip) const
    {
        GpuGSplatParams params{};
        params.modelView = view * model;
        params.projection = projection;
        params.viewport[0] = viewportWidth;
        params.viewport[1] = viewportHeight;
        params.viewport[2] = viewportWidth > 0.0f ? 1.0f / viewportWidth : 0.0f;
        params.viewport[3] = viewportHeight > 0.0f ? 1.0f / viewportHeight : 0.0f;
        params.splatCount = static_cast<uint32_t>(_resource->numSplats());
        params.shBands = 0;
        params.cameraOrtho = orthographic ? 1u : 0u;
        params.output[0] = _alphaClip;
        params.output[1] = static_cast<float>(vsmMode);
        params.output[2] = farClip;
        return params;
    }

    Vector3 GSplatInstance::sortDirection(const Matrix4& model, const Vector3& cameraForward)
    {
        // Weight i is the camera forward projected onto the model's transformed axis i.
        const Vector3 weights(
            Vector3(model.getColumn(0)).dot(cameraForward),
            Vector3(model.getColumn(1)).dot(cameraForward),
            Vector3(model.getColumn(2)).dot(cameraForward));

        // Normalising preserves the order and keeps the sorter's movement epsilon on a unit vector.
        const float length = weights.length();
        return length > 1e-8f ? weights * (1.0f / length) : Vector3(0.0f, 0.0f, 1.0f);
    }
}

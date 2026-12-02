// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 31.10.2026
//
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "core/math/vector4.h"

namespace visutwin::canvas
{
    class Camera;
    class Compute;
    class ComputePass;
    class GraphicsDevice;
    class Shader;
    class Texture;

    /**
     * Reads a camera's scene depth back without stalling over a grid of samples of a normalized
     * viewport region (from the bottom-left): the linear depth in world units at each cell's centre,
     * infinity where nothing rendered, delivered at a later frame, rows bottom-up.
     * The camera must render a scene depth (requestSceneDepthMap or a camera frame consumer).
     */
    class SceneDepthReader
    {
    public:
        using Callback = std::function<void(const std::vector<float>& samples)>;

        SceneDepthReader(const std::shared_ptr<GraphicsDevice>& device, Camera* camera);
        ~SceneDepthReader();

        SceneDepthReader(const SceneDepthReader&) = delete;
        SceneDepthReader& operator=(const SceneDepthReader&) = delete;

        /// False, queuing nothing, when the camera rendered no depth in its last frame or the device has
        /// no compute.
        bool read(const Vector4& rect, uint32_t width, uint32_t height, Callback callback);

        /// Reads still to be dispatched or delivered.
        size_t pendingReads() const;

    private:
        struct Request;
        struct State;

        void dispatchRequests();

        std::shared_ptr<GraphicsDevice> _device;
        Camera* _camera = nullptr;
        std::shared_ptr<Shader> _shader;
        std::shared_ptr<ComputePass> _pass;
        // Shared with the read callbacks, which may outlive the reader.
        std::shared_ptr<State> _state;
    };
}

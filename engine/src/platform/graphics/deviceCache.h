// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.10.2025
//
#pragma once

#include <functional>
#include <memory>

#include "graphicsDevice.h"

namespace visutwin::canvas
{
    /**
     * Shared resources per device, dropped when the device is destroyed.
     */
    class DeviceCache
    {
    public:
        void remove(GraphicsDevice* device);

        template <class T>
        std::shared_ptr<T> get(const std::shared_ptr<GraphicsDevice>& device,
                               std::function<std::shared_ptr<T>()> onCreate);

    private:
        void handleDeviceLost(GraphicsDevice* device);

        std::unordered_map<GraphicsDevice*, std::shared_ptr<void>> _cache;
    };

    template<typename T>
    std::shared_ptr<T> DeviceCache::get(const std::shared_ptr<GraphicsDevice>& device, std::function<std::shared_ptr<T>()> onCreate) {
        auto it = _cache.find(device.get());

        if (it == _cache.end()) {
            auto resource = onCreate();

            _cache[device.get()] = std::static_pointer_cast<void>(resource);

            // A raw pointer: the callbacks live on the device, so capturing the shared_ptr would
            // keep the device alive forever.
            auto* deviceRaw = device.get();
            auto destroyCallback = [this, deviceRaw]() {
                remove(deviceRaw);
            };

            auto deviceLostCallback = [this, deviceRaw]() {
                handleDeviceLost(deviceRaw);
            };

            device->on("destroy", destroyCallback);
            device->on("devicelost", deviceLostCallback);

            return resource;
        }

        return std::static_pointer_cast<T>(_cache[device.get()]);
    }
}

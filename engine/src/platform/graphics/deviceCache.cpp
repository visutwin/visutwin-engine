// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.10.2025
//
#include "deviceCache.h"

namespace visutwin::canvas
{
    void DeviceCache::remove(GraphicsDevice* device) {
        auto it = _cache.find(device);
        if (it != _cache.end()) {
            auto resource = it->second;

            _cache.erase(it);
        }
    }

    void DeviceCache::handleDeviceLost(GraphicsDevice* device)
    {
        auto it = _cache.find(device);
        if (it != _cache.end()) {
            auto resource = it->second;

            // Nothing is told of the loss: a resource has no common loseContext interface.
        }
    }
}
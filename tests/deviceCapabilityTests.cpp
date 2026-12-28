// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.09.2026
//
// The device capability queries and what keys on them, through a stub device that answers "no"
// (no real GPU here does): a VSM_16F request without half-float targets resolves to PCF3 while the
// request is remembered (and the per-frame replay of it keeps the shadow map), and the shadow
// resolution is clamped to maxTextureSize, or maxCubeMapSize for an omni.

#include <iostream>
#include <memory>

#include "scene/light.h"
#include "scene/renderer/shadowMap.h"
#include "support/stubDevice.h"

using namespace visutwin::canvas;

namespace
{
    /// A device that creates nothing and only answers capability questions.
    class StubDevice final : public test::StubGraphicsDevice
    {
    public:
        /// Answers nothing, so every capability reads its base-class default.
        StubDevice() = default;

        StubDevice(const int maxTexture, const int maxCube, const bool halfFloatRenderable)
        {
            setMaxTextureSize(maxTexture);
            setMaxCubeMapSize(maxCube);
            setTextureHalfFloatRenderable(halfFloatRenderable);
        }
    };

    void giveShadowMap(Light& light)
    {
        light.setShadowMap(ShadowMap::createAtlas(nullptr, nullptr));
    }

    bool checkDefaults()
    {
        // An unanswered capability behaves as the literals it replaced: 4096, and no float
        // render targets, so a feature is lost rather than a target refused.
        StubDevice bare;
        const GraphicsDevice* device = &bare;
        if (device->maxTextureSize() != 4096 || device->maxCubeMapSize() != 4096) {
            std::cerr << "the dimension defaults no longer match the 4096 literals they"
                         " replaced, so an unanswering backend changed behaviour\n";
            return false;
        }
        if (device->textureFloatRenderable()) {
            std::cerr << "textureFloatRenderable defaults to true, so a backend that never"
                         " answers claims a capability it was never asked about\n";
            return false;
        }
        if (device->textureFloatFilterable()) {
            std::cerr << "textureFloatFilterable defaults to true, so a backend that never"
                         " answers has shaders trust a filter the sampler may not apply\n";
            return false;
        }
        if (device->maxVolumeSize() != 2048) {
            std::cerr << "maxVolumeSize no longer defaults to Metal's, which a null device's volumes rely on\n";
            return false;
        }
        if (device->textureNorm16Filterable()) {
            std::cerr << "textureNorm16Filterable defaults to true, so a backend that never"
                         " answers has 16-bit textures it may not sample\n";
            return false;
        }
        if (device->supportsTimestampQuery()) {
            std::cerr << "supportsTimestampQuery is true without a profiler\n";
            return false;
        }
        return true;
    }

    bool checkVsmFallback()
    {
        StubDevice noHalfFloat(16384, 16384, false);
        Light light(&noHalfFloat);

        light.setShadowType(SHADOW_VSM_16F);
        if (light.shadowType() != SHADOW_PCF3_32F) {
            std::cerr << "VSM_16F was kept on a device with no half-float render target;"
                         " the shadow pass has nowhere to write its moments\n";
            return false;
        }
        if (light.requestedShadowType() != SHADOW_VSM_16F) {
            std::cerr << "the fallback overwrote what the caller asked for\n";
            return false;
        }

        // syncToLight pushes the same request every frame; compared with the RESOLVED type it
        // would drop the shadow map on each replay.
        giveShadowMap(light);
        light.setShadowType(SHADOW_VSM_16F);
        if (light.shadowMap() == nullptr) {
            std::cerr << "replaying the same VSM_16F request dropped the shadow map, so"
                         " the per-frame sync would reallocate it forever\n";
            return false;
        }

        // A device that CAN render the moments keeps the type it was given.
        StubDevice capable(16384, 16384, true);
        Light capableLight(&capable);
        capableLight.setShadowType(SHADOW_VSM_16F);
        if (capableLight.shadowType() != SHADOW_VSM_16F) {
            std::cerr << "VSM_16F fell back on a device that supports it\n";
            return false;
        }
        return true;
    }

    bool checkResolutionClamp()
    {
        // The 2D and cube limits are separate, so an omni is clamped against its own.
        StubDevice device(8192, 2048, true);

        Light spot(&device);
        spot.setType(LightType::LIGHTTYPE_SPOT);
        spot.setShadowResolution(16384);
        if (spot.shadowResolution() != 8192) {
            std::cerr << "the shadow resolution was not clamped to maxTextureSize (got "
                      << spot.shadowResolution() << ")\n";
            return false;
        }

        Light omni(&device);
        omni.setType(LightType::LIGHTTYPE_OMNI);
        omni.setShadowResolution(4096);
        if (omni.shadowResolution() != 2048) {
            std::cerr << "an omni's cube shadow map was clamped against the 2D limit"
                         " instead of maxCubeMapSize (got " << omni.shadowResolution()
                      << ")\n";
            return false;
        }

        // Two requests that clamp equal must not drop the map a second time.
        giveShadowMap(omni);
        omni.setShadowResolution(8192);
        if (omni.shadowMap() == nullptr) {
            std::cerr << "two oversized requests that clamp to the same resolution"
                         " dropped the shadow map twice\n";
            return false;
        }
        return true;
    }
}

int main()
{
    const bool ok = checkDefaults() && checkVsmFallback() && checkResolutionClamp();
    if (!ok) {
        std::cerr << "device capability tests FAILED\n";
        return 1;
    }
    std::cout << "device capability tests passed\n";
    return 0;
}

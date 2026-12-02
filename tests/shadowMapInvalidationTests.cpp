// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2026
//
// The renderer allocates a light's shadow map only when it is null, so every setter that changes
// what the map must be (cascades, shadow type, resolution, castShadows) has to drop it. Each must
// also be a no-op on an unchanged value: LightComponent::syncToLight replays every property each frame.

#include <iostream>
#include <memory>

#include "scene/light.h"
#include "scene/renderer/shadowMap.h"

using namespace visutwin::canvas;

namespace
{
    // A stand-in map: createAtlas does no device work, so no GraphicsDevice is needed.
    void giveShadowMap(Light& light)
    {
        light.setShadowMap(ShadowMap::createAtlas(nullptr, nullptr));
    }

    bool expectDropped(const char* what, Light& light)
    {
        if (light.shadowMap() != nullptr) {
            std::cerr << what << " kept the old shadow map; it is allocated once and"
                         " only when null, so the map now disagrees with the light\n";
            return false;
        }
        return true;
    }

    bool expectKept(const char* what, Light& light)
    {
        if (light.shadowMap() == nullptr) {
            std::cerr << what << " dropped the shadow map although nothing changed;"
                         " syncToLight replays every property each frame, so this"
                         " reallocates the map forever\n";
            return false;
        }
        return true;
    }

    bool checkResolution()
    {
        Light light(nullptr);
        light.setShadowResolution(2048);
        giveShadowMap(light);

        light.setShadowResolution(2048);
        if (!expectKept("setShadowResolution with an unchanged value", light)) {
            return false;
        }

        light.setShadowResolution(512);
        if (!expectDropped("setShadowResolution", light)) {
            return false;
        }
        if (light.shadowResolution() != 512) {
            std::cerr << "setShadowResolution did not store the new value\n";
            return false;
        }
        return true;
    }

    bool checkShadowType()
    {
        Light light(nullptr);
        light.setShadowType(SHADOW_PCF3_32F);
        giveShadowMap(light);

        light.setShadowType(SHADOW_PCF3_32F);
        if (!expectKept("setShadowType with an unchanged value", light)) {
            return false;
        }

        // PCF stores depth, VSM moments in a colour attachment: the map must be rebuilt.
        light.setShadowType(SHADOW_VSM_16F);
        return expectDropped("setShadowType", light);
    }

    bool checkNumCascades()
    {
        Light light(nullptr);
        light.setNumCascades(1);
        giveShadowMap(light);

        light.setNumCascades(1);
        if (!expectKept("setNumCascades with an unchanged value", light)) {
            return false;
        }

        light.setNumCascades(4);
        return expectDropped("setNumCascades", light);
    }

    bool checkCastShadows()
    {
        Light light(nullptr);
        // castShadows() folds the mask in, and a bare Light defaults to MASK_NONE; this stands in
        // for the MASK_AFFECT_DYNAMIC a LightComponent pushes. NOTE: upstream defaults the mask to
        // MASK_AFFECT_DYNAMIC, this port does not.
        light.setMask(MaskType::MASK_AFFECT_DYNAMIC);
        light.setCastShadows(true);
        giveShadowMap(light);

        light.setCastShadows(true);
        if (!expectKept("setCastShadows with an unchanged value", light)) {
            return false;
        }

        // Nothing reads the map with shadows off, so it is released.
        light.setCastShadows(false);
        if (!expectDropped("setCastShadows(false)", light)) {
            return false;
        }

        // Off-to-off must not re-drop: destroyShadowMap re-arms the update mode each time.
        light.setShadowUpdateMode(ShadowUpdateType::SHADOWUPDATE_NONE);
        light.setCastShadows(false);
        if (light.shadowUpdateMode() != ShadowUpdateType::SHADOWUPDATE_NONE) {
            std::cerr << "setCastShadows(false) on a light that already had shadows off"
                         " re-armed the update mode, so a static shadow would re-render"
                         " every frame\n";
            return false;
        }

        // Back on must leave a null map so the renderer allocates a fresh one.
        light.setCastShadows(true);
        if (light.shadowMap() != nullptr) {
            std::cerr << "setCastShadows(true) did not leave the map null for the"
                         " renderer to allocate\n";
            return false;
        }
        if (!light.castShadows()) {
            std::cerr << "setCastShadows(true) did not store the new value\n";
            return false;
        }
        return true;
    }

    // A light whose shadow counts as rendered would never fill the replacement map.
    bool checkUpdateModeRearmed()
    {
        Light light(nullptr);
        light.setShadowResolution(2048);
        giveShadowMap(light);
        light.setShadowUpdateMode(ShadowUpdateType::SHADOWUPDATE_NONE);

        light.setShadowResolution(1024);
        if (light.shadowUpdateMode() != ShadowUpdateType::SHADOWUPDATE_THISFRAME) {
            std::cerr << "dropping the shadow map left the light at SHADOWUPDATE_NONE,"
                         " so nothing will ever render into the new map\n";
            return false;
        }

        // A light that renders its shadow every frame must not be knocked off that.
        light.setShadowUpdateMode(ShadowUpdateType::SHADOWUPDATE_REALTIME);
        light.setShadowResolution(256);
        if (light.shadowUpdateMode() != ShadowUpdateType::SHADOWUPDATE_REALTIME) {
            std::cerr << "dropping the shadow map downgraded a realtime shadow\n";
            return false;
        }
        return true;
    }

    // An omni light asking for VSM gets PCF3; the resolution follows the light type, so a type
    // change re-resolves the kept request.
    bool checkLocalVsmFallsBack()
    {
        Light light(nullptr);
        light.setShadowType(SHADOW_VSM_16F);
        if (light.shadowType() != SHADOW_VSM_16F) {
            std::cerr << "a directional light asking for VSM did not get it\n";
            return false;
        }
        giveShadowMap(light);
        light.setType(LightType::LIGHTTYPE_SPOT);
        if (light.shadowType() != SHADOW_VSM_16F || light.requestedShadowType() != SHADOW_VSM_16F) {
            std::cerr << "a spot light asking for VSM did not keep it\n";
            return false;
        }
        if (!expectDropped("setType(SPOT)", light)) {
            return false;
        }
        giveShadowMap(light);
        light.setType(LightType::LIGHTTYPE_SPOT);
        if (!expectKept("setType(SPOT) again", light)) {
            return false;
        }
        light.setType(LightType::LIGHTTYPE_OMNI);
        if (light.shadowType() != SHADOW_PCF3_32F || light.requestedShadowType() != SHADOW_VSM_16F) {
            std::cerr << "an omni light asking for VSM did not fall back to PCF3 (or lost the request)\n";
            return false;
        }
        light.setType(LightType::LIGHTTYPE_SPOT);
        if (light.shadowType() != SHADOW_VSM_16F) {
            std::cerr << "back to spot, the kept VSM request was not honoured again\n";
            return false;
        }
        // Setting VSM on a light that is ALREADY an omni resolves at once too.
        Light omni(nullptr);
        omni.setType(LightType::LIGHTTYPE_OMNI);
        omni.setShadowType(SHADOW_VSM_16F);
        if (omni.shadowType() != SHADOW_PCF3_32F) {
            std::cerr << "VSM requested on an existing omni light was not resolved to PCF3\n";
            return false;
        }
        return true;
    }

    // A new light's cascade rects follow its cascade COUNT: setNumCascades(1) returns early on the
    // default count, so a 2x2 default would render every default shadow into one quadrant.
    bool checkDefaultCascadeLayout()
    {
        Light light(nullptr);
        const auto& vp = light.cascadeViewports();
        if (light.numCascades() != 1 || vp[0].getX() != 0.0f || vp[0].getY() != 0.0f ||
            vp[0].getZ() != 1.0f || vp[0].getW() != 1.0f) {
            std::cerr << "a default one-cascade light does not cover its whole shadow map (rect "
                      << vp[0].getX() << ", " << vp[0].getY() << ", " << vp[0].getZ() << ", " << vp[0].getW()
                      << ")\n";
            return false;
        }
        light.setNumCascades(4);
        light.setNumCascades(1);
        if (light.cascadeViewports()[0].getZ() != 1.0f) {
            std::cerr << "back to one cascade, the rect is not the whole map\n";
            return false;
        }
        return true;
    }
}

int main()
{
    const bool ok = checkResolution() && checkShadowType() && checkNumCascades() &&
        checkCastShadows() && checkUpdateModeRearmed() && checkLocalVsmFallsBack() &&
        checkDefaultCascadeLayout();
    if (!ok) {
        std::cerr << "shadow map invalidation tests FAILED\n";
        return 1;
    }
    std::cout << "shadow map invalidation tests passed\n";
    return 0;
}

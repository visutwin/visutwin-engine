// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.10.2025
//

#include "light.h"

#include <algorithm>
#include <cmath>

#include <spdlog/spdlog.h>

#include "graphNode.h"
#include "platform/graphics/graphicsDevice.h"
#include "renderer/shadowRenderer.h"
#include "core/math/defines.h"

namespace visutwin::canvas
{
    LightRenderData::LightRenderData(Camera* camera, int face, Light* light)
        : light(light),
          shadowCamera(ShadowRenderer::createShadowCamera(light->shadowType(), light->type(), face)),
          camera(camera),
          face(face),
          shadowViewport(0, 0, 1, 1),
          shadowScissor(0, 0, 1, 1)
    {
    }

    const std::array<Vector4, 4>& Light::directionalCascadeLayout(const int numCascades)
    {
        // One cascade fills the map; more take quadrants of a 2x2 grid.
        static const std::array<std::array<Vector4, 4>, 4> layouts = {{
            {{ Vector4(0,0,1,1), Vector4(0,0,0,0), Vector4(0,0,0,0), Vector4(0,0,0,0) }},
            {{ Vector4(0,0,0.5f,0.5f), Vector4(0,0.5f,0.5f,0.5f), Vector4(0,0,0,0), Vector4(0,0,0,0) }},
            {{ Vector4(0,0,0.5f,0.5f), Vector4(0,0.5f,0.5f,0.5f), Vector4(0.5f,0,0.5f,0.5f), Vector4(0,0,0,0) }},
            {{ Vector4(0,0,0.5f,0.5f), Vector4(0,0.5f,0.5f,0.5f), Vector4(0.5f,0,0.5f,0.5f), Vector4(0.5f,0.5f,0.5f,0.5f) }}
        }};
        return layouts[static_cast<size_t>(std::clamp(numCascades, 1, 4) - 1)];
    }

    Light::Light(GraphicsDevice* graphicsDevice)
        : _device(graphicsDevice)
    {
        // setNumCascades returns early for the default count, so the default layout is set here
        // from the same table.
        _cascadeViewports = directionalCascadeLayout(_numCascades);
    }

    bool Light::castShadows() const
    {
        return _castShadows && _mask != MaskType::MASK_BAKE && _mask != MaskType::MASK_NONE;
    }

    void Light::setCastShadows(const bool value)
    {
        if (_castShadows == value) {
            return;
        }
        _castShadows = value;

        // Turning shadows off frees the map. The early-out above matters: syncToLight replays
        // every property each frame, and an unconditional drop would re-render static shadows
        // every frame. Every setter that drops the map owes the same guard.
        destroyShadowMap();
    }

    int Light::numShadowFaces() const
    {
        if (_type == LightType::LIGHTTYPE_DIRECTIONAL) {
            return shadowCascadeCount();
        }
        if (_type == LightType::LIGHTTYPE_OMNI) {
            return 6;
        }
        return 1;
    }

    int Light::numCascades() const
    {
        return _numCascades;
    }

    void Light::setNumCascades(int value)
    {
        value = std::clamp(value, 1, 4);
        if (_numCascades == value) {
            return;
        }
        _numCascades = value;

        _cascadeViewports = directionalCascadeLayout(value);

        _shadowMatrixPalette.fill(0.0f);
        _shadowCascadeDistances.fill(0.0f);

        destroyShadowMap();
    }

    void Light::setShadowBounds(const std::optional<BoundingBox>& bounds)
    {
        if (bounds.has_value() != _shadowBounds.has_value()) {
            // A single map in place of the cascades, or the cascades back.
            _shadowBounds = bounds;
            _shadowMatrixPalette.fill(0.0f);
            _shadowCascadeDistances.fill(0.0f);
            destroyShadowMap();
            return;
        }
        if (!bounds) {
            return;
        }
        const auto equal = [](const Vector3& a, const Vector3& b) {
            return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
        };
        const bool same = equal(bounds->center(), _shadowBounds->center()) &&
            equal(bounds->halfExtents(), _shadowBounds->halfExtents());
        if (!same) {
            _shadowBounds = bounds;
            // A cached shadow renders once for the new bounds.
            if (_shadowUpdateMode == ShadowUpdateType::SHADOWUPDATE_NONE) {
                _shadowUpdateMode = ShadowUpdateType::SHADOWUPDATE_THISFRAME;
            }
        }
    }

    void Light::setShadowResolution(int value)
    {
        value = std::max(value, 1);
        // A light built without a device keeps the value; ShadowMap::create clamps it too.
        if (_device) {
            const int limit = _type == LightType::LIGHTTYPE_OMNI
                ? _device->maxCubeMapSize() : _device->maxTextureSize();
            value = std::min(value, limit);
        }
        if (_shadowResolution == value) {
            return;
        }
        _shadowResolution = value;

        // The map is allocated only when null, so it must be dropped for its size to follow.
        // Render data is kept, unlike setShadowType: the shadow camera holds no size-dependent
        // state, and an omni's caster classification for this frame would be lost.
        destroyShadowMap();
    }

    ShadowType Light::resolveShadowType(const ShadowType requested) const
    {
        // VSM needs an RGBA16F colour attachment; without one, fall back to PCF3.
        if (requested == SHADOW_VSM_16F && _device && !_device->textureHalfFloatRenderable()) {
            spdlog::warn("Light: VSM_16F needs half-float render targets, which this "
                "device lacks — falling back to PCF3");
            return SHADOW_PCF3_32F;
        }
        // Omni lights do not support VSM.
        if (requested == SHADOW_VSM_16F && _type == LightType::LIGHTTYPE_OMNI) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                spdlog::warn("Light: VSM_16F shadows are not supported for omni lights — "
                    "falling back to PCF3");
            }
            return SHADOW_PCF3_32F;
        }
        return requested;
    }

    void Light::setType(const LightType type)
    {
        // Two names for one light: the shadow and cookie passes ask for an omni.
        const LightType value = type == LightType::LIGHTTYPE_POINT ? LightType::LIGHTTYPE_OMNI : type;
        if (_type == value) {
            return;
        }
        _type = value;
        // Both the resolved shadow type and the map's shape (a cube for omni) depend on the light
        // type, so render data and map are rebuilt.
        _shadowType = resolveShadowType(_requestedShadowType);
        _renderData.clear();
        destroyShadowMap();
    }

    void Light::setShadowType(const ShadowType value)
    {
        // Compare against the request: syncToLight replays it every frame, and a request that
        // resolves differently would otherwise drop the map every frame.
        if (_requestedShadowType == value) {
            return;
        }
        _requestedShadowType = value;

        const ShadowType resolved = resolveShadowType(value);
        if (_shadowType == resolved) {
            return;
        }
        _shadowType = resolved;

        // Shadow cameras cache type-dependent state (clear colour) and the map format differs:
        // rebuild both.
        _renderData.clear();
        destroyShadowMap();
    }

    void Light::destroyShadowMap()
    {
        _shadowMap = nullptr;

        // Re-arm, or nothing would ever render into the replacement.
        if (_shadowUpdateMode == ShadowUpdateType::SHADOWUPDATE_NONE) {
            _shadowUpdateMode = ShadowUpdateType::SHADOWUPDATE_THISFRAME;
        }
    }

    void Light::invalidateRenderData(const Camera* camera)
    {
        std::erase_if(_renderData, [camera](const std::unique_ptr<LightRenderData>& rd) {
            return rd && rd->camera == camera;
        });
        if (_latestDirectionalFitCamera == camera) {
            _latestDirectionalFitCamera = nullptr;
        }
    }

    const LightRenderData* Light::findRenderData(const Camera* camera, const int face) const
    {
        for (const auto& rd : _renderData) {
            if (rd && rd->camera == camera && rd->face == face) {
                return rd.get();
            }
        }
        return nullptr;
    }

    void Light::storeDirectionalFit(Camera* camera)
    {
        LightRenderData* rd = getRenderData(camera, 0);
        rd->shadowMatrixPalette = _shadowMatrixPalette;
        rd->shadowCascadeDistances = _shadowCascadeDistances;
        rd->hasDirectionalFit = true;
        _latestDirectionalFitCamera = camera;
    }

    Camera* Light::directionalFitCamera(Camera* camera) const
    {
        // A shadow with shadow bounds is fitted once for all cameras, under no camera.
        if (_shadowBounds) {
            return nullptr;
        }
        const LightRenderData* rd = findRenderData(camera, 0);
        if ((rd && rd->hasDirectionalFit) || !_latestDirectionalFitCamera) {
            return camera;
        }
        return _latestDirectionalFitCamera;
    }

    const std::array<float, 64>& Light::shadowMatrixPalette(const Camera* camera) const
    {
        if (_shadowBounds) {
            camera = nullptr;
        }
        const LightRenderData* rd = findRenderData(camera, 0);
        if (rd && rd->hasDirectionalFit) {
            return rd->shadowMatrixPalette;
        }
        const LightRenderData* latest = findRenderData(_latestDirectionalFitCamera, 0);
        return latest && latest->hasDirectionalFit ? latest->shadowMatrixPalette : _shadowMatrixPalette;
    }

    const std::array<float, 4>& Light::shadowCascadeDistances(const Camera* camera) const
    {
        if (_shadowBounds) {
            camera = nullptr;
        }
        const LightRenderData* rd = findRenderData(camera, 0);
        if (rd && rd->hasDirectionalFit) {
            return rd->shadowCascadeDistances;
        }
        const LightRenderData* latest = findRenderData(_latestDirectionalFitCamera, 0);
        return latest && latest->hasDirectionalFit ? latest->shadowCascadeDistances : _shadowCascadeDistances;
    }

    BoundingSphere Light::boundingSphere() const
    {
        if (!_node) {
            return BoundingSphere(Vector3(0.0f), 0.0f);
        }
        // The translation column, since GraphNode::position() is not const.
        const auto& world = _node->worldTransform();
        const Vector3 position(world.getColumn(3));
        if (_type != LightType::LIGHTTYPE_SPOT) {
            return BoundingSphere(position, _range);
        }

        // The cone bound ("cull that cone"): past 45 degrees the sphere through the rim centred
        // at range*cos on the axis, else the sphere through apex and rim, radius range / (2 cos).
        // The light shines along its node's -Y.
        Vector3 axis = Vector3(world.getColumn(1)) * -1.0f;
        if (axis.lengthSquared() < 1e-8f) {
            axis = Vector3(0.0f, -1.0f, 0.0f);
        } else {
            axis = axis.normalized();
        }

        const float outerRadians = _outerConeAngle * DEG_TO_RAD;
        const float cosOuter = std::cos(outerRadians);
        if (_outerConeAngle > 45.0f) {
            const float radius = _range * std::sin(outerRadians);
            return BoundingSphere(position + axis * (_range * cosOuter), radius);
        }
        // cosOuter >= cos(45 deg) here, so the division is safe.
        const float radius = _range / (2.0f * cosOuter);
        return BoundingSphere(position + axis * radius, radius);
    }

    LightRenderData* Light::getRenderData(Camera* camera, int face)
    {
        for (const auto& rd : _renderData) {
            if (rd->camera == camera && rd->face == face) {
                return rd.get();
            }
        }

        auto rd = std::make_unique<LightRenderData>(camera, face, this);
        auto* rdPtr = rd.get();
        _renderData.push_back(std::move(rd));
        return rdPtr;
    }
}

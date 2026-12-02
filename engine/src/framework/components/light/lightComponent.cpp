// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.02.2026
//
#include "lightComponent.h"

#include "framework/components/componentRegistry.h"

#include <cmath>
#include <numbers>

#include "framework/engine.h"
#include "framework/entity.h"
#include "scene/light.h"

namespace visutwin::canvas
{
    LightComponent::LightComponent(IComponentSystem* system, Entity* entity) : Component(system, entity)
    {
        listInstance(this);
    }

    LightComponent::~LightComponent()
    {
        unlistInstance();
    }

    Light* LightComponent::light() const
    {
        if (!_light) {
            // The Light needs the device to clamp the shadow resolution and to refuse VSM_16F without
            // half-float targets; with no engine yet, ShadowMap::create clamps at allocation.
            const Entity* owner = entity();
            const Engine* engine = owner ? owner->engine() : nullptr;
            _light = std::make_unique<Light>(engine ? engine->graphicsDevice().get() : nullptr);
        }
        syncToLight();
        return _light.get();
    }

    void LightComponent::onEnable()
    {
        // Every consumer sweeps the LightComponent list by active(); the hooks keep the Light's enabled
        // state current at once.
        syncToLight();
    }

    void LightComponent::onDisable()
    {
        syncToLight();
    }

    void LightComponent::syncToLight() const
    {
        if (!_light) {
            return;
        }
        _light->setType(_type);
        // active(), not enabled(): the shadow and cookie passes gate on Light::enabled().
        _light->setEnabled(active());
        // visibleThisFrame is Renderer::cullLights'; setting it here would cull nothing.
        _light->setCastShadows(_castShadows);
        _light->setMask(static_cast<MaskType>(_mask));
        _light->setShadowDistance(_shadowDistance);
        _light->setShadowResolution(_shadowResolution);
        _light->setShadowType(_shadowType);
        _light->setVsmBlurSize(_vsmBlurSize);
        _light->setVsmBlurMode(_vsmBlurMode);
        _light->setVsmBias(_vsmBias);
        _light->setPenumbraSize(_penumbraSize);
        _light->setPenumbraFalloff(_penumbraFalloff);
        _light->setNumCascades(_numCascades);
        _light->setShadowBounds(_shadowBounds);
        _light->setCascadeDistribution(_cascadeDistribution);
        _light->setCascadeBlend(_cascadeBlend);
        _light->setShadowBias(toLightShadowBias(_shadowBias));
        _light->setNormalBias(_shadowNormalBias);
        _light->setShadowIntensity(_shadowIntensity);
        _light->setShadowSamples(_shadowSamples);
        _light->setShadowBlockerSamples(_shadowBlockerSamples);
        _light->setRange(_range);
        _light->setOuterConeAngle(_outerConeAngle);
        _light->setCookie(_cookie);
        _light->setCookieIntensity(_cookieIntensity);
        _light->setCookieChannel(_cookieChannel);
        _light->setCookieFalloff(_cookieFalloff);
        {
            // The 2x2 the shader applies about the cookie's centre: (c/sx, -s/sx, s/sy, c/sy).
            Vector4 transform(1.0f, 0.0f, 0.0f, 1.0f);
            if (_cookieAngle != 0.0f || _cookieScale) {
                const float sx = _cookieScale ? _cookieScale->x : 1.0f;
                const float sy = _cookieScale ? _cookieScale->y : 1.0f;
                const float radians = _cookieAngle * (std::numbers::pi_v<float> / 180.0f);
                const float c = std::cos(radians);
                const float s = std::sin(radians);
                transform = Vector4(c / sx, -s / sx, s / sy, c / sy);
            }
            _light->setCookieTransform(transform);
            // DEVIATION: an offset alone keeps the identity 2x2; upstream's Vec4(1, 1, 0, 0) maps v onto u.
            _light->setCookieOffset(_cookieOffset.value_or(Vector2(0.0f, 0.0f)));
        }
        _light->setNode(_entity);

        // Once, not every sync: see shadowUpdateMode().
        if (_shadowUpdateModePending) {
            _light->setShadowUpdateMode(_shadowUpdateMode);
            _shadowUpdateModePending = false;
        }
    }

    void LightComponent::setShadowBias(const float value)
    {
        _shadowBias = value;
        if (_light) {
            _light->setShadowBias(toLightShadowBias(value));
        }
    }

    float LightComponent::lightUnitConversion(const LightType type, const float outerAngleRadians,
        const float innerAngleRadians)
    {
        switch (type) {
        case LightType::LIGHTTYPE_SPOT: {
            const float falloffEnd = std::cos(outerAngleRadians);
            const float falloffStart = std::cos(innerAngleRadians);
            return 2.0f * std::numbers::pi_v<float> * ((1.0f - falloffStart) + (falloffStart - falloffEnd) / 2.0f);
        }
        case LightType::LIGHTTYPE_OMNI:
        case LightType::LIGHTTYPE_POINT:
            return 4.0f * std::numbers::pi_v<float>;
        default:
            // Directional (lux); an area light has no conversion.
            return 1.0f;
        }
    }

    float LightComponent::renderIntensity(const bool physicalUnits) const
    {
        if (!physicalUnits) {
            return _intensity;
        }
        constexpr float degToRad = std::numbers::pi_v<float> / 180.0f;
        const float conversion = lightUnitConversion(_type, _outerConeAngle * degToRad, _innerConeAngle * degToRad);
        return conversion > 0.0f ? _luminance / conversion : 0.0f;
    }

    void LightComponent::cloneFrom(const Component* source)
    {
        const auto* src = dynamic_cast<const LightComponent*>(source);
        if (!src) {
            return;
        }
        _type = src->_type;
        _color = src->_color;
        _intensity = src->_intensity;
        _luminance = src->_luminance;
        _range = src->_range;
        _innerConeAngle = src->_innerConeAngle;
        _outerConeAngle = src->_outerConeAngle;
        _falloffMode = src->_falloffMode;
        _mask = src->_mask;
        _castShadows = src->_castShadows;
        _shadowBias = src->_shadowBias;
        _shadowNormalBias = src->_shadowNormalBias;
        _shadowIntensity = src->_shadowIntensity;
        _shadowSamples = src->_shadowSamples;
        _shadowBlockerSamples = src->_shadowBlockerSamples;
        _shadowDistance = src->_shadowDistance;
        _shadowResolution = src->_shadowResolution;
        _shadowUpdateMode = src->_shadowUpdateMode;
        _shadowUpdateModePending = true;
        _shadowType = src->_shadowType;
        _vsmBlurSize = src->_vsmBlurSize;
        _vsmBlurMode = src->_vsmBlurMode;
        _vsmBias = src->_vsmBias;
        _numCascades = src->_numCascades;
        _shadowBounds = src->_shadowBounds;
        _cascadeDistribution = src->_cascadeDistribution;
        _cascadeBlend = src->_cascadeBlend;
        _cookie = src->_cookie;
        _cookieIntensity = src->_cookieIntensity;
        _cookieChannel = src->_cookieChannel;
        _cookieFalloff = src->_cookieFalloff;
        _cookieAngle = src->_cookieAngle;
        _cookieScale = src->_cookieScale;
        _cookieOffset = src->_cookieOffset;
        _shape = src->_shape;
        _volumetricScattering = src->_volumetricScattering;
        _penumbraSize = src->_penumbraSize;
        _penumbraFalloff = src->_penumbraFalloff;
        _layers = src->_layers;
        syncToLight();
        setEnabled(src->enabled());
    }

    Vector3 LightComponent::direction() const
    {
        if (!_entity) {
            return Vector3(0.0f, -1.0f, 0.0f);
        }

        const auto& world = _entity->worldTransform();
        Vector3 up = Vector3(world.getColumn(1));
        up = up * -1.0f;

        if (up.lengthSquared() < 1e-8f) {
            return Vector3(0.0f, -1.0f, 0.0f);
        }

        return up.normalized();
    }

    Vector3 LightComponent::position() const
    {
        if (!_entity) {
            return Vector3(0.0f);
        }
        return _entity->position();
    }
}

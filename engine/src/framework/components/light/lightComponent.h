// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.09.2025
//

#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "core/math/color.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/shape/boundingBox.h"
#include "framework/components/component.h"
#include "scene/constants.h"

namespace visutwin::canvas
{
    class Light;
    class Texture;

    class LightComponent : public Component
    {
    public:
        LightComponent(IComponentSystem* system, Entity* entity);
        ~LightComponent() override;

        void initializeComponentData() override {}


        // Keep the backing Light's enabled state in step with active().
        void onEnable() override;
        void onDisable() override;

        // Created on first access.
        Light* light() const;

        const Color& color() const { return _color; }
        void setColor(const Color& color) { _color = color; }

        float intensity() const { return _intensity; }
        void setIntensity(const float intensity) { _intensity = intensity; }

        /// Candela (spot, omni) or lux (directional), used instead of the intensity under
        /// physical units.
        float luminance() const { return _luminance; }
        void setLuminance(const float value) { _luminance = value; }

        /// What rendering must read instead of intensity().
        float renderIntensity(bool physicalUnits) const;

        /// Luminous intensity per unit of luminance; spot cone angles in RADIANS.
        static float lightUnitConversion(LightType type, float outerAngleRadians = 0.78539816f,
            float innerAngleRadians = 0.0f);

        LightType type() const { return _type; }
        void setType(const LightType type) { _type = type; }

        float range() const { return _range; }
        void setRange(const float range) { _range = range; }

        float innerConeAngle() const { return _innerConeAngle; }
        void setInnerConeAngle(const float angleDegrees) { _innerConeAngle = angleDegrees; }

        float outerConeAngle() const { return _outerConeAngle; }
        void setOuterConeAngle(const float angleDegrees) { _outerConeAngle = angleDegrees; }

        LightFalloff falloffMode() const { return _falloffMode; }
        void setFalloffMode(const LightFalloff mode) { _falloffMode = mode; }

        uint32_t mask() const { return _mask; }
        void setMask(const uint32_t value) { _mask = value; }

        bool castShadows() const { return _castShadows; }
        void setCastShadows(const bool castShadows) { _castShadows = castShadows; }

        /**
         * REALTIME (default), THISFRAME (once) or NONE. Unlike other properties it is pushed to
         * the Light only at creation and after a set, never per frame: the renderer consumes a
         * THISFRAME request by setting NONE, and a replay would re-arm it every frame.
         */
        ShadowUpdateType shadowUpdateMode() const { return _shadowUpdateMode; }
        void setShadowUpdateMode(const ShadowUpdateType mode)
        {
            _shadowUpdateMode = mode;
            _shadowUpdateModePending = true;
        }

        /**
         * A 0..1 authoring value, remapped to the Light's NEGATIVE internal bias
         * (toLightShadowBias), which makes `shadowBias * -1000` a positive polygon offset.
         */
        float shadowBias() const { return _shadowBias; }
        void setShadowBias(const float value);

        static float toLightShadowBias(float value)
        {
            return -0.01f * (value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value));
        }

        float shadowNormalBias() const { return _shadowNormalBias; }
        void setShadowNormalBias(const float value) { _shadowNormalBias = value; }

        float shadowIntensity() const { return _shadowIntensity; }
        void setShadowIntensity(const float value) { _shadowIntensity = value; }

        /// PCSS filter and blocker-search taps. One pair per shader variant: the layer's first
        /// shadowed directional light supplies it for both slots.
        int shadowSamples() const { return _shadowSamples; }
        void setShadowSamples(const int value) { _shadowSamples = value < 1 ? 1 : value; }
        int shadowBlockerSamples() const { return _shadowBlockerSamples; }
        void setShadowBlockerSamples(const int value) { _shadowBlockerSamples = value < 1 ? 1 : value; }

        float shadowDistance() const { return _shadowDistance; }
        void setShadowDistance(const float value) { _shadowDistance = value; }

        int shadowResolution() const { return _shadowResolution; }
        void setShadowResolution(const int value) { _shadowResolution = value; }

        ShadowType shadowType() const { return _shadowType; }
        void setShadowType(const ShadowType value) { _shadowType = value; }

        // VSM only: taps of the moments blur (odd, >= 3).
        int vsmBlurSize() const { return _vsmBlurSize; }
        void setVsmBlurSize(const int value) { _vsmBlurSize = value < 3 ? 3 : value; }
        BlurMode vsmBlurMode() const { return _vsmBlurMode; }
        void setVsmBlurMode(const BlurMode value) { _vsmBlurMode = value; }

        // VSM only: the variance floor. Larger removes edge flicker but detaches contact shadows.
        float vsmBias() const { return _vsmBias; }
        void setVsmBias(const float value) { _vsmBias = value < 0.0f ? 0.0f : value; }

        // PCSS: world-space light size and growth curve.
        float penumbraSize() const { return _penumbraSize; }
        void setPenumbraSize(const float value) { _penumbraSize = value < 0.0f ? 0.0f : value; }
        float penumbraFalloff() const { return _penumbraFalloff; }
        void setPenumbraFalloff(const float value) { _penumbraFalloff = value < 1.0f ? 1.0f : value; }

        int numCascades() const { return _numCascades; }
        void setNumCascades(const int value) { _numCascades = value; }

        /// Directional only: one shadow map fitted to this world box for every camera instead of
        /// per-camera cascades (Light::setShadowBounds); nullopt for the cascades.
        const std::optional<BoundingBox>& shadowBounds() const { return _shadowBounds; }
        void setShadowBounds(const std::optional<BoundingBox>& value) { _shadowBounds = value; }

        float cascadeDistribution() const { return _cascadeDistribution; }
        void setCascadeDistribution(const float value) { _cascadeDistribution = value; }

        float cascadeBlend() const { return _cascadeBlend; }
        // A FRACTION of each cascade's range (and of the shadow distance, for the
        // far fade), clamped to [0, 1]; 0 turns both off.
        void setCascadeBlend(const float value) { _cascadeBlend = std::clamp(value, 0.0f, 1.0f); }

        // --- Light Cookie ---
        // 2D for a spot, a cubemap for an omni; directional has none. Borrowed: keep it alive.
        Texture* cookie() const { return _cookie; }
        void setCookie(Texture* value) { _cookie = value; }

        float cookieIntensity() const { return _cookieIntensity; }
        void setCookieIntensity(const float value) { _cookieIntensity = value; }

        CookieChannel cookieChannel() const { return _cookieChannel; }
        void setCookieChannel(const CookieChannel value) { _cookieChannel = value; }

        // Spot only: false lets the clipped cookie alone shape the beam, without cone falloff.
        bool cookieFalloff() const { return _cookieFalloff; }
        void setCookieFalloff(const bool value) { _cookieFalloff = value; }

        /// Spot only: rotation in degrees and scale about the cookie's centre, offset in its UV.
        float cookieAngle() const { return _cookieAngle; }
        void setCookieAngle(const float value) { _cookieAngle = value; }
        const std::optional<Vector2>& cookieScale() const { return _cookieScale; }
        void setCookieScale(const std::optional<Vector2>& value) { _cookieScale = value; }
        const std::optional<Vector2>& cookieOffset() const { return _cookieOffset; }
        void setCookieOffset(const std::optional<Vector2>& value) { _cookieOffset = value; }

        /// An area shape is sized by the entity's scale; under clustered lighting it shades as
        /// punctual unless the scene enables that shape.
        LightShape shape() const { return _shape; }
        void setShape(const LightShape value) { _shape = value; }

        /// A clustered spot or omni light's strength in volumetric fog; 0 keeps it out.
        float volumetricScattering() const { return _volumetricScattering; }
        void setVolumetricScattering(const float value) { _volumetricScattering = std::max(value, 0.0f); }

        // The node's -Y axis.
        Vector3 direction() const;
        Vector3 position() const;

        const std::vector<int>& layers() const { return _layers; }
        void setLayers(const std::vector<int>& layers) { _layers = layers; }
        bool rendersLayer(const int layerId) const
        {
            if (_layers.empty()) {
                return true;
            }
            return std::find(_layers.begin(), _layers.end(), layerId) != _layers.end();
        }

        void cloneFrom(const Component* source) override;

    private:
        void syncToLight() const;


        mutable std::unique_ptr<Light> _light;

        LightType _type = LightType::LIGHTTYPE_DIRECTIONAL;
        Color _color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        float _intensity = 1.0f;
        float _luminance = 0.0f;
        float _range = 10.0f;
        float _innerConeAngle = 40.0f;
        float _outerConeAngle = 45.0f;
        // glTF lights set inverse-squared.
        LightFalloff _falloffMode = LightFalloff::LIGHTFALLOFF_LINEAR;
        uint32_t _mask = MASK_AFFECT_DYNAMIC;
        bool _castShadows = false;
        ShadowUpdateType _shadowUpdateMode = ShadowUpdateType::SHADOWUPDATE_REALTIME;
        // See shadowUpdateMode().
        mutable bool _shadowUpdateModePending = true;
        float _shadowBias = 0.05f;
        float _shadowNormalBias = 0.0f;
        float _shadowIntensity = 1.0f;
        int _shadowSamples = 16;
        int _shadowBlockerSamples = 16;
        float _shadowDistance = 40.0f;
        int _shadowResolution = 1024;
        ShadowType _shadowType = SHADOW_PCF3_32F;
        int _vsmBlurSize = 11;
        BlurMode _vsmBlurMode = BLUR_GAUSSIAN;
        float _penumbraSize = 1.0f;
        float _penumbraFalloff = 1.0f;
        float _vsmBias = 0.0025f;
        int _numCascades = 1;                // see Light::_numCascades
        std::optional<BoundingBox> _shadowBounds;
        float _cascadeDistribution = 0.5f;
        float _cascadeBlend = 0.0f;
        Texture* _cookie = nullptr;
        float _cookieIntensity = 1.0f;
        CookieChannel _cookieChannel = CookieChannel::COOKIE_CHANNEL_RGB;
        bool _cookieFalloff = true;
        float _cookieAngle = 0.0f;
        std::optional<Vector2> _cookieScale;
        std::optional<Vector2> _cookieOffset;
        LightShape _shape = LightShape::LIGHTSHAPE_PUNCTUAL;
        float _volumetricScattering = 1.0f;
        std::vector<int> _layers = {LAYERID_WORLD};
    };
}

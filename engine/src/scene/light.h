// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.09.2025
//
#pragma once

#include <cstdint>
#include <vector>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>

#include "camera.h"
#include "constants.h"
#include "core/math/vector2.h"
#include "core/math/vector4.h"
#include "core/shape/boundingBox.h"
#include "core/shape/boundingSphere.h"
#include "platform/graphics/graphicsDevice.h"
#include "renderer/shadowMap.h"

namespace visutwin::canvas
{
    class Light;
    class MeshInstance;

    /// The fixed depth bias a directional PCF shadow compare takes (the real bias is the shadow
    /// pass's polygon offset); the forward pass and the volumetric fog must use the same one.
    inline constexpr float kDirectionalPcfDepthBias = 0.0001f;

    /**
     * @brief Per-face shadow rendering data: shadow camera, viewport, and scissor.
     * @ingroup group_scene_lighting
     */
    class LightRenderData
    {
    public:
        LightRenderData(Camera* camera, int face, Light* light);

        Light* light;

        std::unique_ptr<Camera> shadowCamera;

        Camera* camera;

        int face;

        // (x, y, width, height).
        Vector4 shadowViewport;

        Vector4 shadowScissor;

        // Casters this face draws, prepared when the light is culled (omni classification, spot
        // cone, directional cascade fit) so the pass does not sweep the scene again.
        std::vector<MeshInstance*> visibleCasters;
        // The renderVersion visibleCasters was filled in; the list holds raw pointers and is used
        // only in that frame.
        int visibleCastersFrame = -1;

        // Directional, face 0: the fit made for `camera`, which that camera samples (realtime
        // directional shadows are fitted and rendered per camera).
        std::array<float, 64> shadowMatrixPalette = {};
        std::array<float, 4> shadowCascadeDistances = {};
        bool hasDirectionalFit = false;

        // Directional with shadow bounds: world half size of the whole map, border included
        // (PCSS converts between map and world by it).
        float projectionCompensation = 0.0f;
    };

    /**
     * @brief Directional, point, spot, or area light with shadow mapping and cookie projection.
     * @ingroup group_scene_lighting
     */
    class Light
    {
    public:
        explicit Light(GraphicsDevice* graphicsDevice);

        bool atlasViewportAllocated() const { return _atlasViewportAllocated; }
        void setAtlasViewportAllocated(bool value) { _atlasViewportAllocated = value; }

        // True on the frame the atlas hands this light a different slot: re-render shadow and cookie.
        bool atlasSlotUpdated() const { return _atlasSlotUpdated; }
        void setAtlasSlotUpdated(const bool value) { _atlasSlotUpdated = value; }

        // The cookie's uploadVersion last copied into the cookie atlas; a change copies it again.
        uint64_t cookieRenderVersion() const { return _cookieRenderVersion; }
        void setCookieRenderVersion(const uint64_t value) { _cookieRenderVersion = value; }

        // Clustered atlas slot (LightTextureAtlas), normalized with a top-left origin, and the
        // bookkeeping that keeps it across frames.
        const Vector4& atlasViewport() const { return _atlasViewport; }
        void setAtlasViewport(const Vector4& value) { _atlasViewport = value; }
        int atlasSlotIndex() const { return _atlasSlotIndex; }
        void setAtlasSlotIndex(const int value) { _atlasSlotIndex = value; }
        int atlasVersion() const { return _atlasVersion; }
        void setAtlasVersion(const int value) { _atlasVersion = value; }
        // Importance-sized slots: needsClear is set when the new slot may hold another size's
        // depth (the pass clears it whole); wantedLevel is the last level asked for, -1 before
        // the first, kept against small coverage changes.
        bool atlasSlotNeedsClear() const { return _atlasSlotNeedsClear; }
        void setAtlasSlotNeedsClear(const bool value) { _atlasSlotNeedsClear = value; }
        int atlasWantedLevel() const { return _atlasWantedLevel; }
        void setAtlasWantedLevel(const int value) { _atlasWantedLevel = value; }

        // Largest viewport fraction any camera sees this frame (Renderer::cullLights); ranks
        // lights for atlas and main-array slots.
        float maxScreenSize() const { return _maxScreenSize; }
        void setMaxScreenSize(const float value) { _maxScreenSize = value; }

        bool enabled() const { return _enabled; }
        void setEnabled(const bool value) { _enabled = value; }

        // 2D for spot, cube for omni. Non-owning: the app owns the texture.
        Texture* cookie() const { return _cookie; }
        void setCookie(Texture* value) { _cookie = value; }

        float cookieIntensity() const { return _cookieIntensity; }
        void setCookieIntensity(const float value) { _cookieIntensity = value; }

        CookieChannel cookieChannel() const { return _cookieChannel; }
        void setCookieChannel(const CookieChannel value) { _cookieChannel = value; }

        // Spot only. False skips the cone falloff, so the cookie's projection shapes the beam.
        bool cookieFalloff() const { return _cookieFalloff; }
        void setCookieFalloff(const bool value) { _cookieFalloff = value; }

        // Spot only: the cookie's 2x2 turn/scale about its centre as mat2 columns (x, y), (z, w),
        // and the offset added before it.
        const Vector4& cookieTransform() const { return _cookieTransform; }
        void setCookieTransform(const Vector4& value) { _cookieTransform = value; }
        const Vector2& cookieOffset() const { return _cookieOffset; }
        void setCookieOffset(const Vector2& value) { _cookieOffset = value; }

        // World to cookie-UV projection for a spot cookie (LightCamera::evalSpotCookieMatrix);
        // omni cookies ignore it.
        const Matrix4& cookieMatrix() const { return _cookieMatrix; }
        void setCookieMatrix(const Matrix4& value) { _cookieMatrix = value; }

        /**
         * True when any camera's frustum reached the light this frame: a union over cameras, for
         * the shadow map and cookie work, not a per-camera visibility. Always true for
         * directional lights.
         */
        bool visibleThisFrame() const { return _visibleThisFrame; }
        void setVisibleThisFrame(const bool value) { _visibleThisFrame = value; }

        /**
         * World sphere bounding the light's influence: the range sphere for omni, the cone's bound
         * for a spot. Meaningless for a directional light.
         */
        BoundingSphere boundingSphere() const;

        LightType type() const { return _type; }
        // Re-resolves the shadow type for the new light type.
        void setType(LightType value);

        bool castShadows() const;
        void setCastShadows(bool value);

        MaskType mask() const { return _mask; }
        void setMask(const MaskType value) { _mask = value; }

        ShadowUpdateType shadowUpdateMode() const { return _shadowUpdateMode; }
        void setShadowUpdateMode(const ShadowUpdateType mode) { _shadowUpdateMode = mode; }

        int numShadowFaces() const;

        int numCascades() const;
        void setNumCascades(int value);

        /**
         * A directional light with bounds renders ONE shadow map fitted to the box, once a frame,
         * for every camera, with no shadow distance, fade or cascade blend; nullopt renders the
         * cascades. Changing the bounds re-renders a cached shadow once.
         */
        void setShadowBounds(const std::optional<BoundingBox>& bounds);
        const std::optional<BoundingBox>& shadowBounds() const { return _shadowBounds; }
        int shadowCascadeCount() const { return _shadowBounds ? 1 : _numCascades; }
        bool usesCascadeBlend() const { return _cascadeBlend > 0.0f && !_shadowBounds; }

        float cascadeDistribution() const { return _cascadeDistribution; }
        void setCascadeDistribution(const float value) { _cascadeDistribution = value; }

        float cascadeBlend() const { return _cascadeBlend; }
        void setCascadeBlend(const float value) { _cascadeBlend = value; }

        const std::array<Vector4, 4>& cascadeViewports() const { return _cascadeViewports; }
        /// The atlas rects of `numCascades` directional cascades.
        static const std::array<Vector4, 4>& directionalCascadeLayout(int numCascades);
        const std::array<float, 64>& shadowMatrixPalette() const { return _shadowMatrixPalette; }
        float* shadowMatrixPaletteData() { return _shadowMatrixPalette.data(); }
        const std::array<float, 4>& shadowCascadeDistances() const { return _shadowCascadeDistances; }
        float* shadowCascadeDistancesData() { return _shadowCascadeDistances.data(); }

        /// Keeps the current palette and splits as `camera`'s directional fit.
        void storeDirectionalFit(Camera* camera);
        /// `camera` when it has a fit, else the latest fit's camera (a one-shot shadow is sampled
        /// with the fit it was rendered with).
        Camera* directionalFitCamera(Camera* camera) const;
        const std::array<float, 64>& shadowMatrixPalette(const Camera* camera) const;
        const std::array<float, 4>& shadowCascadeDistances(const Camera* camera) const;

        // Owned: replacing it or destroying the light frees the old GPU textures.
        ShadowMap* shadowMap() const { return _shadowMap.get(); }
        void setShadowMap(std::shared_ptr<ShadowMap> value) { _shadowMap = std::move(value); }

        LightRenderData* getRenderData(Camera* camera, int face);
        /// Every face's data of every camera this light has rendered for.
        const std::vector<std::unique_ptr<LightRenderData>>& renderDataList() const { return _renderData; }

        // Must be called when a camera is destroyed: render data is keyed on Camera*, and a new
        // camera at the same address would reuse stale state.
        void invalidateRenderData(const Camera* camera);

        /// The shadow type actually rendered (VSM falls back to PCF3 without half-float targets);
        /// requestedShadowType is kept so replaying the same value does not drop the map.
        ShadowType shadowType() const { return _shadowType; }
        ShadowType requestedShadowType() const { return _requestedShadowType; }
        void setShadowType(ShadowType value);

        GraphNode* node() const { return _node; }
        void setNode(GraphNode* value) { _node = value; }

        float shadowDistance() const { return _shadowDistance; }
        void setShadowDistance(const float value) { _shadowDistance = value; }

        int shadowResolution() const { return _shadowResolution; }

        // Drops the shadow map on a change: it is allocated only when null, so it would keep its
        // old size.
        void setShadowResolution(int value);

        // VSM: blur kernel taps (odd).
        int vsmBlurSize() const { return _vsmBlurSize; }
        void setVsmBlurSize(const int value) { _vsmBlurSize = value < 3 ? 3 : value; }
        BlurMode vsmBlurMode() const { return _vsmBlurMode; }
        void setVsmBlurMode(const BlurMode value) { _vsmBlurMode = value; }

        // VSM: scale of the variance floor in Chebyshev's inequality.
        float vsmBias() const { return _vsmBias; }
        void setVsmBias(const float value) { _vsmBias = std::max(value, 0.0f); }

        // PCSS: world-space light size driving the penumbra width.
        float penumbraSize() const { return _penumbraSize; }
        void setPenumbraSize(const float value) { _penumbraSize = std::max(value, 0.0f); }

        // PCSS: penumbra growth curve (>= 1; 1 = linear in blocker distance).
        float penumbraFalloff() const { return _penumbraFalloff; }
        void setPenumbraFalloff(const float value) { _penumbraFalloff = std::max(value, 1.0f); }

        float shadowBias() const { return _shadowBias; }
        void setShadowBias(const float value) { _shadowBias = value; }

        float normalBias() const { return _normalBias; }
        void setNormalBias(const float value) { _normalBias = value; }

        // 1 = full shadow, 0 = none.
        float shadowIntensity() const { return _shadowIntensity; }
        void setShadowIntensity(const float value) { _shadowIntensity = value; }

        int shadowSamples() const { return _shadowSamples; }
        void setShadowSamples(const int value) { _shadowSamples = value; }
        int shadowBlockerSamples() const { return _shadowBlockerSamples; }
        void setShadowBlockerSamples(const int value) { _shadowBlockerSamples = value; }

        const Matrix4& shadowViewProjection() const { return _shadowViewProjection; }
        void setShadowViewProjection(const Matrix4& value) { _shadowViewProjection = value; }

        float range() const { return _range; }
        /// Near clip of the local shadow camera: range / 1000, which every depth reconstruction
        /// must use too (AGENTS.md).
        float localShadowNearClip() const { return std::max(range(), 0.1f) / 1000.0f; }
        void setRange(const float value) { _range = value; }

        float outerConeAngle() const { return _outerConeAngle; }
        void setOuterConeAngle(const float value) { _outerConeAngle = value; }

        GraphicsDevice* device() const { return _device; }

    private:
        // Drops the shadow map and re-arms a shadow already considered rendered, since nothing
        // would render into the new map.
        void destroyShadowMap();

        ShadowType resolveShadowType(ShadowType requested) const;

        GraphicsDevice* _device;


        bool _atlasViewportAllocated = false;

        bool _atlasSlotUpdated = false;
        bool _atlasSlotNeedsClear = false;
        uint64_t _cookieRenderVersion = 0;

        Vector4 _atlasViewport = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        int _atlasSlotIndex = -1;
        int _atlasVersion = -1;
        int _atlasWantedLevel = -1;
        float _maxScreenSize = 0.0f;

        bool _enabled = false;

        Texture* _cookie = nullptr;

        float _cookieIntensity = 1.0f;

        CookieChannel _cookieChannel = CookieChannel::COOKIE_CHANNEL_RGB;

        bool _cookieFalloff = true;
        Vector4 _cookieTransform = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
        Vector2 _cookieOffset = Vector2(0.0f, 0.0f);

        Matrix4 _cookieMatrix = Matrix4::identity();

        bool _visibleThisFrame = false;

        LightType _type = LightType::LIGHTTYPE_DIRECTIONAL;

        bool _castShadows = false;

        MaskType _mask = MaskType::MASK_AFFECT_DYNAMIC;

        ShadowUpdateType _shadowUpdateMode = ShadowUpdateType::SHADOWUPDATE_NONE;

        // One cascade: a one-shot directional shadow with more breaks when the camera moves
        // (cascades are picked by view depth, AGENTS.md).
        int _numCascades = 1;
        std::optional<BoundingBox> _shadowBounds;
        float _cascadeDistribution = 0.5f;   // 0=linear splits, 1=logarithmic, 0.5=practical blend
        float _cascadeBlend = 0.0f;          // fraction: 0 = off, else dither + far fade

        // Normalized rects per cascade, from directionalCascadeLayout (constructor and setter).
        std::array<Vector4, 4> _cascadeViewports{};

        // Per-cascade viewport-scaled view-projections.
        std::array<float, 64> _shadowMatrixPalette = {};

        // Far distance of each cascade.
        std::array<float, 4> _shadowCascadeDistances = {};

        std::shared_ptr<ShadowMap> _shadowMap;

        std::vector<std::unique_ptr<LightRenderData>> _renderData;
        Camera* _latestDirectionalFitCamera = nullptr;

        const LightRenderData* findRenderData(const Camera* camera, int face) const;

        ShadowType _shadowType = SHADOW_PCF3_32F;
        ShadowType _requestedShadowType = SHADOW_PCF3_32F;

        GraphNode* _node = nullptr;

        float _shadowDistance = 40.0f;

        int _shadowResolution = 1024;
        int _vsmBlurSize = 11;
        BlurMode _vsmBlurMode = BLUR_GAUSSIAN;
        float _vsmBias = 0.0025f;
        float _penumbraSize = 1.0f;
        float _penumbraFalloff = 1.0f;

        float _shadowBias = -0.0005f;

        float _normalBias = 0.0f;

        float _shadowIntensity = 1.0f;
        int _shadowSamples = 16;
        int _shadowBlockerSamples = 16;

        Matrix4 _shadowViewProjection = Matrix4::identity();

        float _range = 10.0f;
        float _outerConeAngle = 45.0f;
    };
}

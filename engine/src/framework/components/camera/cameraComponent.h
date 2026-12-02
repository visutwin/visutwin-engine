// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2025
//
#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/math/matrix4.h"
#include "framework/components/component.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "scene/camera.h"
#include "scene/constants.h"
#include "scene/graphics/composeColorSettings.h"

namespace visutwin::canvas
{
    class CameraFrameEffect;
    class RenderPassCameraFrame;
    class TaaEffect;

    struct CameraComponentData
    {
    };

    struct DofSettings
    {
        bool enabled = false;
        bool nearBlur = false;
        float focusDistance = 100.0f;
        float focusRange = 10.0f;
        float blurRadius = 3.0f;
        int blurRings = 4;
        int blurRingPoints = 5;
        bool highQuality = true;
    };

    struct TaaSettings
    {
        bool enabled = false;
        bool highQuality = true;
        float jitter = 1.0f;
        /// Accumulate frames rendered at RenderingSettings::renderTargetScale into the full
        /// resolution. Moving objects may blur or ghost more than under TAA alone.
        bool upscale = false;
        /// Reproject moved and deformed surfaces through a motion-vector map, which TAA then
        /// renders; off, a moving object smears.
        /// DEVIATION: upstream reprojects through the depth alone; turn this off to compare.
        bool motionVectors = true;
    };

    struct SsaoSettings
    {
        bool enabled = false;
        bool blurEnabled = true;
        float intensity = 0.5f;
        float power = 6.0f;
        float radius = 30.0f;
        int samples = 12;
        float minAngle = 10.0f;
        float scale = 1.0f;
        bool randomize = false;
        // "combine": the compose pass multiplies the final image; "lighting": the forward pass
        // applies AO to the ambient while shading.
        std::string_view type = "combine";
    };

    // Screen-space contact shadows: a short depth march toward the camera's first two
    // shadow-casting directional lights, multiplied into their shadow in the opaque forward pass.
    // Renders through a camera frame and its depth prepass.
    struct ContactShadowSettings
    {
        bool enabled = false;
        // World units: set to the scene's scale.
        float length = 0.3f;
        // How far behind the depth it shows an occluder is taken to extend, in world units.
        float thickness = 0.1f;
        // 4-64.
        int steps = 16;
        float intensity = 1.0f;
    };

    // Height fog ray-marched at reduced resolution against the directional shadow, then
    // depth-aware upsampled and composited as `scene * transmittance + inscatter`.
    struct VolumetricFogSettings
    {
        bool enabled = false;

        // Relative to the scene target.
        float scale = 0.5f;

        int steps = 24;

        float tint[3] = {1.0f, 1.0f, 1.0f};

        // Density at (and below) heightBase, where the exponential falloff starts.
        float density = 0.01f;

        float heightBase = 0.0f;
        float heightFalloff = 0.05f;

        // Scales absorption without changing in-scattering.
        float extinction = 1.0f;

        // Henyey-Greenstein asymmetry, -1..1; positive scatters forward.
        float anisotropy = 0.6f;

        float intensity = 1.0f;

        float ambientColor[3] = {1.0f, 1.0f, 1.0f};
        float ambientIntensity = 0.02f;

        // World units.
        float maxDistance = 300.0f;

        // 0 ignores shadows, 1 gives full light shafts.
        float shadowIntensity = 1.0f;

        // Clustered omni and spot lights scatter too, each through its own volume (a light opts
        // out with LightComponent::setVolumetricScattering(0)).
        bool localOmniLights = false;
        bool localSpotLights = false;
        // The local lights' brightness, and localSteps (2..64) per light volume.
        float localIntensity = 1.0f;
        int localSteps = 12;
    };

    // The scene formats a camera frame tries by default (RenderingSettings::renderFormats).
    inline std::vector<PixelFormat> defaultCameraFrameRenderFormats()
    {
        return {PixelFormat::PIXELFORMAT_RG11B10F, PixelFormat::PIXELFORMAT_RGBA16F, PixelFormat::PIXELFORMAT_RGBA32F};
    }

    // The compose pass's colour settings come from ComposeColorSettings.
    struct RenderingSettings : ComposeColorSettings
    {
        // A debug view compose shows instead of the image ("scene", "depth", "bloom", "ssao",
        // "dofcoc", "dofblur", "vignette" or an effect's); black when nothing produces it. Does
        // not by itself make the camera render through a frame.
        std::string composeDebug;
        float renderTargetScale = 1.0f;
        float sharpness = 0.0f;
        float bloomIntensity = 0.0f;  // 0 = disabled

        // MSAA of the scene target, clamped to the device maximum. Changing samples, stencil,
        // renderFormats or bloomHighQuality rebuilds the camera frame's targets.
        int samples = 1;

        bool stencil = false;

        // Tried in order (GraphicsDevice::renderableHdrFormat), RGBA8 without bloom when none
        // fits. RG11B10F has NO ALPHA and no negatives: ask for RGBA16F when either matters.
        std::vector<PixelFormat> renderFormats = defaultCameraFrameRenderFormats();

        // The chain also stops once a mip would go below 2 px.
        int bloomBlurLevel = 16;

        // Soft-knee high pass in scene-referred units, before exposure; 0 = none.
        float bloomThreshold = 0.0f;

        // Bloom from the full-resolution scene after TAA instead of its half-resolution copy.
        bool bloomHighQuality = false;
        /// Renders a motion-vector map each frame (Camera::motionVectorMap); TAA can also ask
        /// for it (TaaSettings::motionVectors).
        bool motionVectors = false;

        // Render through a camera frame even when nothing else asks for one.
        bool useCameraFrame = false;
    };

    /*
    * Renders the scene from its entity, looking down the entity's -Z.
    */
    class CameraComponent : public Component
    {
    public:
        CameraComponent(IComponentSystem* system, Entity* entity);
        ~CameraComponent();


        const Matrix4& projectionMatrix() const { return _camera->projectionMatrix(); }

        // TONEMAP_INHERIT (default) uses Scene::toneMapping; applies to the forward path and a
        // camera frame's compose alike.
        int toneMapping() const { return _camera->toneMapping(); }
        void setToneMapping(const int value) { _camera->setToneMapping(value); }

        /// World-space planes clipping everything the camera renders (Camera::setClippingPlanes).
        void setClippingPlanes(const std::span<const Plane> planes) { _camera->setClippingPlanes(planes); }
        const std::vector<Plane>& clippingPlanes() const { return _camera->clippingPlanes(); }
        void setClipIntersection(const bool value) { _camera->setClipIntersection(value); }
        bool clipIntersection() const { return _camera->clipIntersection(); }

        void initializeComponentData() override;

        void cloneFrom(const Component* source) override;

        // Passes replacing the camera's default rendering; an empty list restores it.
        const std::vector<std::shared_ptr<RenderPass>>& renderPasses() const { return _camera->renderPasses(); }
        void setRenderPasses(const std::vector<std::shared_ptr<RenderPass>>& passes) { _camera->setRenderPasses(passes); }

        /// Camera::afterPasses.
        std::vector<std::shared_ptr<RenderPass>>& afterPasses() { return _camera->afterPasses(); }
        const std::vector<std::shared_ptr<RenderPass>>& afterPasses() const { return _camera->afterPasses(); }

        bool renderSceneColorMap() const { return _renderSceneColorMap > 0; }

        bool renderSceneDepthMap() const { return _renderSceneDepthMap > 0; }

        void requestSceneColorMap(bool enabled);
        void requestSceneDepthMap(bool enabled);

        /// The renderer's single depth-map request for a camera drawing an order-independent
        /// transparency layer.
        void setOitDepthRequest(bool enabled);

        /// Counted request for the Hi-Z pyramid (hiZMapHandle()), built ahead of the after-passes;
        /// requests the scene depth map too.
        void requestHiZ(bool enabled);

        /// Traces SSR through the Hi-Z pyramid (requested here). Only under a camera frame, whose
        /// pyramid is of this frame's depth; elsewhere the fixed-step march runs silently.
        [[nodiscard]] bool ssrHiZ() const { return _ssrHiZ; }
        void setSsrHiZ(bool enabled);
        bool renderHiZ() const { return _renderHiZ > 0; }
        const std::shared_ptr<HiZMapHandle>& hiZMapHandle() const { return _camera->hiZMapHandle(); }

        /// Stable handles naming the camera's latest scene maps, rendered only on request or when
        /// its camera frame needs them (Compute::setSceneDepthMap / setSceneColorMap).
        const std::shared_ptr<SceneDepthMapHandle>& sceneDepthMapHandle() const { return _camera->sceneDepthMapHandle(); }
        const std::shared_ptr<SceneColorMapHandle>& sceneColorMapHandle() const { return _camera->sceneColorMapHandle(); }

        /// Changing the mipmaps reallocates the grab's texture.
        bool sceneColorMapMipmaps() const { return _camera->sceneColorMapMipmaps(); }
        void setSceneColorMapMipmaps(const bool value) { _camera->setSceneColorMapMipmaps(value); }
        MipmapFilter sceneColorMapMipmapFilter() const { return _camera->sceneColorMapMipmapFilter(); }
        void setSceneColorMapMipmapFilter(const MipmapFilter value) { _camera->setSceneColorMapMipmapFilter(value); }

        Camera* camera() { return _camera; }

        const Camera* camera() const { return _camera; }

        /// True when the camera renders through an offscreen camera frame: any effect reading the
        /// scene back, and MSAA or a render scale, which describe that frame's target.
        bool onPostprocessing() const
        {
            const bool needsSceneTarget = _rendering.useCameraFrame || _rendering.motionVectors ||
                _rendering.samples > 1 || _rendering.renderTargetScale != 1.0f;
            return (_dof.enabled || _taa.enabled || _ssao.enabled || _volumetricFog.enabled || _contactShadows.enabled ||
                    _rendering.bloomIntensity > 0.0f || _rendering.sharpness > 0.0f ||
                    _rendering.changesImage() || needsSceneTarget || hasActiveFrameEffect());
        }

        /// Screen space is canvas points unless a width and height are given.
        Vector3 screenToWorld(float x, float y, float z,
                              std::optional<float> width = std::nullopt,
                              std::optional<float> height = std::nullopt) const;

        /// From the TOP-left, y down; canvas points unless a width and height are given.
        Vector3 worldToScreen(const Vector3& worldCoord,
                              std::optional<float> width = std::nullopt,
                              std::optional<float> height = std::nullopt) const;

        /// Replaces the scene's fog for this camera (copied); null restores the scene's.
        [[nodiscard]] const FogParams* fog() const { return _camera ? _camera->fog() : nullptr; }
        void setFog(const FogParams* fog) { if (_camera) { _camera->setFog(fog); } }

        const std::vector<int>& layers() const { return _layers; }
        void setLayers(const std::vector<int>& layers) { _layers = layers; }

        const DofSettings& dof() const { return _dof; }
        DofSettings& dof() { return _dof; }
        void setDofEnabled(bool enabled);
        void setDof(const DofSettings& value)
        {
            setDofEnabled(value.enabled);
            _dof = value;
        }
        std::shared_ptr<RenderTarget> dofSceneRenderTarget() const { return _dofSceneRenderTarget; }

        const TaaSettings& taa() const { return _taa; }
        TaaSettings& taa() { return _taa; }
        void setTaaEnabled(bool enabled);
        void setTaa(const TaaSettings& value)
        {
            setTaaEnabled(value.enabled);
            _taa = value;
            if (_camera) {
                _camera->setJitter(_taa.enabled ? std::max(_taa.jitter, 0.0f) : 0.0f);
            }
        }
        /// Configured by taa(); not in frameEffects().
        [[nodiscard]] const std::shared_ptr<TaaEffect>& taaEffect() const { return _taaEffect; }

        const SsaoSettings& ssao() const { return _ssao; }
        SsaoSettings& ssao() { return _ssao; }
        void setSsaoEnabled(bool enabled);
        void setSsao(const SsaoSettings& value)
        {
            setSsaoEnabled(value.enabled);
            _ssao = value;
        }

        const ContactShadowSettings& contactShadows() const { return _contactShadows; }
        ContactShadowSettings& contactShadows() { return _contactShadows; }

        const VolumetricFogSettings& volumetricFog() const { return _volumetricFog; }
        VolumetricFogSettings& volumetricFog() { return _volumetricFog; }
        void setVolumetricFog(const VolumetricFogSettings& value) { _volumetricFog = value; }

        const RenderingSettings& rendering() const { return _rendering; }
        RenderingSettings& rendering() { return _rendering; }
        void setRendering(const RenderingSettings& value) { _rendering = value; }

        /// Co-owns the effect; a duplicate id is refused with a warning. An active effect makes
        /// the camera render through a camera frame. Not copied by Entity::clone.
        bool addFrameEffect(const std::shared_ptr<CameraFrameEffect>& effect);
        /// Its passes are destroyed at the frame's next rebuild.
        void removeFrameEffect(const std::shared_ptr<CameraFrameEffect>& effect);
        [[nodiscard]] std::shared_ptr<CameraFrameEffect> frameEffect(std::string_view id) const;
        [[nodiscard]] const std::vector<std::shared_ptr<CameraFrameEffect>>& frameEffects() const { return _frameEffects; }
        [[nodiscard]] bool hasActiveFrameEffect() const;
        /// The built-in effects (TAA), then the registered ones, in run order.
        [[nodiscard]] const std::vector<std::shared_ptr<CameraFrameEffect>>& allFrameEffects() const { return _allFrameEffects; }
        [[nodiscard]] bool frameEffectRendersSky() const;
        [[nodiscard]] float frameEffectJitter() const;
        /// Called by the renderer each frame. Leaving the frame drops a jitter the frame gave,
        /// never one set on the camera directly.
        void applyFrameEffectJitter(bool rendersThroughFrame);

        std::shared_ptr<RenderPassCameraFrame> cameraFrame() const { return _cameraFrame; }
        void setCameraFrame(const std::shared_ptr<RenderPassCameraFrame>& frame) { _cameraFrame = frame; }

        /**
         * Render order across cameras: SMALLER first; a stable sort, so equal priorities keep
         * construction order. Express ordering dependencies here, not by construction order.
         */
        int priority() const { return _priority; }
        void setPriority(const int value);

        bool rendersLayer(const int layerId) const
        {
            if (_layers.empty()) {
                return true;
            }
            return std::find(_layers.begin(), _layers.end(), layerId) != _layers.end();
        }

    private:

        Camera* _camera = nullptr;

        // Request counts.
        int _renderSceneColorMap = 0;

        int _renderSceneDepthMap = 0;
        bool _oitDepthRequested = false;
        int _renderHiZ = 0;
        bool _ssrHiZ = false;

        DofSettings _dof;
        TaaSettings _taa;
        SsaoSettings _ssao;
        ContactShadowSettings _contactShadows;
        VolumetricFogSettings _volumetricFog;
        RenderingSettings _rendering;
        std::shared_ptr<Texture> _dofSceneColorTexture;
        std::shared_ptr<RenderTarget> _dofSceneRenderTarget;
        std::shared_ptr<TaaEffect> _taaEffect;
        std::shared_ptr<RenderPassCameraFrame> _cameraFrame;
        std::vector<std::shared_ptr<CameraFrameEffect>> _frameEffects;
        std::vector<std::shared_ptr<CameraFrameEffect>> _allFrameEffects;
        bool _jitterFromFrame = false;
        void rebuildAllFrameEffects();
        void ensureDofRenderTarget();
        bool requiresPostprocessRenderTarget() const { return _dof.enabled || _taa.enabled || _ssao.enabled; }
        void updatePostprocessRenderTargetBinding() const;

        int _priority = 0;
        std::vector<int> _layers = {LAYERID_WORLD, LAYERID_DEPTH, LAYERID_SKYBOX, LAYERID_UI, LAYERID_IMMEDIATE};
    };
}

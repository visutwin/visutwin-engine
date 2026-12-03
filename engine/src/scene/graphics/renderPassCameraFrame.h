// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
//
#pragma once

#include <memory>
#include <utility>
#include <string>
#include <string_view>
#include <vector>

#include "framework/components/camera/cameraComponent.h"
#include "platform/graphics/renderPass.h"
#include "scene/composition/renderAction.h"
#include "scene/constants.h"
#include "cameraFrameEffect.h"
#include "renderPassConstants.h"

namespace visutwin::canvas
{
    class LayerComposition;
    class Renderer;
    class Scene;
    class RenderPassForward;
    class RenderPassOit;
    class RenderPassPrepass;
    class RenderPassOcclusionCull;
    class RenderPassColorGrab;
    class RenderPassMotionVectors;
    class RenderPassDepthGrab;
    class RenderPassSsao;
    class RenderPassVolumetricFog;
    class RenderPassVolumetricFogCombine;
    class RenderPassDownsample;
    class RenderPassBloom;
    class RenderPassDof;
    class RenderPassCompose;

    // The colour settings (ComposeColorSettings) pass from the camera to compose as one block.
    struct CameraFrameOptions : ComposeColorSettings
    {
        std::vector<PixelFormat> formats = defaultCameraFrameRenderFormats();
        bool stencil = false;
        int samples = 1;
        bool sceneColorMap = false;
        // The post-opaque depth copy SSR marches against (CameraComponent::requestSceneDepthMap).
        bool sceneDepthMap = false;
        int lastGrabLayerId = LAYERID_SKYBOX;
        bool lastGrabLayerIsTransparent = false;
        int lastSceneLayerId = LAYERID_IMMEDIATE;
        bool lastSceneLayerIsTransparent = true;
        bool taaEnabled = false;
        bool taaUpscale = false;
        bool taaPlatformScaler = false;
        // Scene render target scale: >1 supersamples, <1 upscales.
        float renderTargetScale = 1.0f;
        bool bloomEnabled = false;
        float bloomIntensity = 0.01f;
        int bloomBlurLevel = 16;
        float bloomThreshold = 0.0f;
        bool bloomHighQuality = false;
        // A depth consumer (tests against the scene depth).
        bool motionVectors = false;
        // A depth consumer that needs the prepass (marched before the scene renders).
        bool contactShadows = false;
        float sharpness = 0.0f;
        std::string_view ssaoType = SSAOTYPE_NONE;
        bool ssaoBlurEnabled = true;
        // "Something samples the scene depth"; whether a prepass renders is prepassRenders().
        bool prepassEnabled = false;
        // Builds a Hi-Z pyramid after the (then rendering) prepass for the in-frame GPU cull.
        bool hiZ = false;
        bool dofEnabled = false;
        bool dofNearBlur = false;
        bool dofHighQuality = true;
        // A depth consumer, and its combine reloads the scene target, which cannot be transient.
        bool fogEnabled = false;

        // Identity, required resources and build key of each active effect: a change rebuilds.
        std::string effectsKey;
        bool effectDepth = false;           // FrameResource::Depth (or PrepassDepth)
        bool effectPrepassDepth = false;    // FrameResource::PrepassDepth: the prepass renders
        bool effectSceneColorHalf = false;
        bool effectSceneTarget = false;
    };

    class RenderPassCameraFrame : public RenderPass
    {
    public:
        // Index of the last action in `actions` a pass stopping at (layer, transparent) renders, from
        // `fromIndex`: fromIndex - 1 for none, or kStopLayerNotInComposition. A disabled stop layer is
        // placed by its position in the composition. Static for tests.
        static constexpr int kStopLayerNotInComposition = -1000000;
        static int findActionIndex(const std::vector<RenderAction*>& actions, LayerComposition* composition,
            int targetLayerId, bool targetTransparent, int fromIndex);

        // Whether sanitized options make a prepass RENDER. Static for tests.
        static bool prepassRenders(const CameraFrameOptions& options);

        RenderPassCameraFrame(const std::shared_ptr<GraphicsDevice>& device, LayerComposition* layerComposition, Scene* scene,
            Renderer* renderer, const std::vector<RenderAction*>& sourceActions, CameraComponent* cameraComponent,
            const std::shared_ptr<RenderTarget>& targetRenderTarget);
        ~RenderPassCameraFrame() override;

        void destroy();
        void reset();
        void update(const CameraFrameOptions& options);
        bool needsReset(const CameraFrameOptions& options) const;
        CameraFrameOptions sanitizeOptions(const CameraFrameOptions& options) const;

        /**
         * Overlays the camera component's settings onto `options`, at construction and every rebuild.
         */
        void applyCameraSettings(CameraFrameOptions& options) const;

        // DEVIATION: upstream builds its own render actions from the composition (addLayers); here the
        // forward renderer hands them over, refreshed each frame without recreating textures.
        void updateSourceActions(const std::vector<RenderAction*>& sourceActions,
            LayerComposition* layerComposition, Scene* scene, Renderer* renderer,
            const std::shared_ptr<RenderTarget>& targetRenderTarget);

        void setRenderTargetScale(float value);
        float renderTargetScale() const { return _renderTargetScale; }

        void frameUpdate() override;

        /// Publishes this frame's scene depth, depth grab and lighting-mode SSAO on the device. Run by the
        /// frame's first pass, not frameUpdate, which runs for every camera while the graph is built.
        void publishSceneInputs() const;

        /// The effects' passes per stage, as of the last rebuild.
        const CameraFrameEffectPasses& effectPasses() const { return _effectStagePasses; }

        const std::shared_ptr<RenderPassMotionVectors>& motionVectorPass() const { return _motionPass; }

    private:
        void setupRenderPasses(const CameraFrameOptions& options);
        void setupEffectPasses(const CameraFrameOptions& options);
        void destroyEffectPasses();
        void createPasses(const CameraFrameOptions& options);
        void updateCameraUseFlags();
        void setupScenePrepass(const CameraFrameOptions& options);
        void createPrepassRenderTarget() const;
        // The camera's target, or the device.
        std::pair<int, int> outputSize() const;
        struct ScenePassesInfo
        {
            int lastAddedIndex = -1;
            bool clearRenderTarget = true;
        };
        ScenePassesInfo setupScenePass(const CameraFrameOptions& options);
        void setupSsaoPass(const CameraFrameOptions& options);
        void setupContactShadowPass(const CameraFrameOptions& options);
        void setupVolumetricFogPass(const CameraFrameOptions& options);
        void setupMotionVectorPass(const CameraFrameOptions& options);
        void setupSceneHalfPass(const CameraFrameOptions& options, Texture* sourceTexture);
        void setupBloomPass(const CameraFrameOptions& options, Texture* inputTexture);
        void setupDofPass(const CameraFrameOptions& options, Texture* inputTexture, Texture* inputTextureHalf);
        void applyDisplaySettings() const;
        void setupComposePass(const CameraFrameOptions& options);
        void setupAfterPass(const CameraFrameOptions& options, const ScenePassesInfo& scenePassesInfo);

        std::vector<std::shared_ptr<RenderPass>> collectPasses() const;
        int appendActionsToPass(const std::shared_ptr<RenderPassForward>& pass, int fromIndex, int toIndex,
            const std::shared_ptr<RenderTarget>& target, bool firstLayerClears = true);
        int findActionIndex(int targetLayerId, bool targetTransparent, int fromIndex) const;
        static std::shared_ptr<RenderAction> cloneActionWithTarget(const RenderAction* source,
            const std::shared_ptr<RenderTarget>& renderTarget);

        CameraFrameOptions _options;
        LayerComposition* _layerComposition = nullptr;
        Scene* _scene = nullptr;
        Renderer* _renderer = nullptr;
        CameraComponent* _cameraComponent = nullptr;
        std::shared_ptr<RenderTarget> _targetRenderTarget;
        std::vector<RenderAction*> _sourceActions;

        PixelFormat _hdrFormat = PixelFormat::PIXELFORMAT_RGBA8;
        bool _bloomEnabled = false;
        bool _sceneHalfEnabled = false;
        float _renderTargetScale = 1.0f;
        std::shared_ptr<RenderPassOptions> _sceneOptions;
        bool _needsReset = false;

        std::shared_ptr<RenderTarget> _sceneRenderTarget;
        // Depth-only target over the sampleable depth for the prepass (single-sampled even under MSAA).
        // Mutable: frameUpdate (const) rebuilds it when the shared depth texture resizes.
        mutable std::shared_ptr<RenderTarget> _prepassRenderTarget;
        std::shared_ptr<Texture> _sceneTexture;
        std::shared_ptr<Texture> _sceneDepthTexture;
        std::shared_ptr<RenderTarget> _sceneHalfRenderTarget;
        std::shared_ptr<Texture> _sceneTextureHalf;

        // Publishes in the frame's first pass, not frameUpdate: that runs for every camera while the
        // graph is built, and would hand each camera the last camera's textures.
        std::shared_ptr<RenderPass> _publishPass;
        std::shared_ptr<RenderPassPrepass> _prePass;
        // Under a requested Hi-Z pyramid (CameraFrameOptions::hiZ): builds it from the prepass
        // depth and culls the GPU-culled instances against it before the scene pass draws.
        std::shared_ptr<RenderPassOcclusionCull> _occlusionCullPass;
        std::shared_ptr<RenderPassForward> _scenePass;
        std::shared_ptr<RenderPassColorGrab> _colorGrabPass;
        std::shared_ptr<RenderPassDepthGrab> _depthGrabPass;
        std::shared_ptr<RenderPassForward> _scenePassTransparent;
        // The first order-independent transparency layer after the grab: its pass (persisted for its
        // targets) and the forward pass of the layers after it.
        std::shared_ptr<RenderPassOit> _oitPass;
        bool _oitActive = false;
        std::shared_ptr<RenderPassForward> _scenePassAfterOit;
        std::shared_ptr<RenderPassSsao> _ssaoPass;
        std::shared_ptr<class RenderPassContactShadows> _contactShadowPass;
        // Under CameraFrameOptions::motionVectors; persisted for its map.
        std::shared_ptr<RenderPassMotionVectors> _motionPass;
        std::shared_ptr<RenderPassVolumetricFog> _volumetricFogPass;
        std::shared_ptr<RenderPassVolumetricFogCombine> _volumetricFogCombinePass;
        // The engine's updatedTime() at this frame's last render; negative before the first.
        mutable double _lastUpdatedTime = -1.0;
        // What applyDisplaySettings last resolved: the exposure compose shows the scene with.
        mutable float _displayExposure = 1.0f;
        // What the half copy is sized from: the scene, or the resolved scene under an upscaling resolve.
        mutable Texture* _halfResizeSource = nullptr;
        std::shared_ptr<RenderPassDownsample> _scenePassHalf;
        std::shared_ptr<RenderPassBloom> _bloomPass;
        std::shared_ptr<RenderPassDof> _dofPass;
        std::shared_ptr<RenderPassCompose> _composePass;
        std::shared_ptr<RenderPassForward> _afterPass;

        // The effects whose passes were created at the last rebuild (destroyPasses goes to these even
        // after the camera let them go); update and frameUpdate go to the camera's current ones.
        std::vector<std::shared_ptr<CameraFrameEffect>> _passEffects;
        CameraFrameEffectPasses _effectStagePasses;
        // SceneTarget single-sampled: a colour-only target over the scene texture, so an effect may
        // sample the depth while drawing. Rebuilt when the shared texture's recorded size moves.
        std::shared_ptr<RenderTarget> _sceneColorTarget;
        mutable int _sceneColorTargetWidth = 0;
        mutable int _sceneColorTargetHeight = 0;

        mutable Texture* _sceneTextureResolved = nullptr;
        std::vector<std::shared_ptr<RenderAction>> _ownedActions;
    };
}
